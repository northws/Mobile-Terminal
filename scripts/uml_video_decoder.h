// Linux Chromium 156 GPU media service. Renderer processes never open sockets.
#ifndef MEDIA_MOJO_SERVICES_UML_VIDEO_DECODER_H_
#define MEDIA_MOJO_SERVICES_UML_VIDEO_DECODER_H_

#include <arpa/inet.h>
#include <endian.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <cstdlib>
#include <string_view>

#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/task/thread_pool.h"
#include "base/threading/sequence_bound.h"
#include "media/base/decoder_buffer.h"
#include "media/base/supported_video_decoder_config.h"
#include "media/base/video_decoder.h"
#include "media/base/video_frame.h"

namespace media {

class UmlVideoDecoder final : public VideoDecoder {
  using Frames = std::vector<scoped_refptr<VideoFrame>>;
  // Only this sequence can touch the codec stream. Reset fences all older
  // decode callbacks, then releases the bridge until the next keyframe.
  class Stream {
   public:
    void Close() { fd_.reset(); }
    bool Open(VideoDecoderConfig config) {
      config_ = std::move(config);
      fd_.reset(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));
      if (!fd_.is_valid()) return false;
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(4052);
      addr.sin_addr.s_addr = htonl(0x0a000202);
      timeval timeout{4, 0};
      int one = 1;
      if (setsockopt(fd_.get(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
          setsockopt(fd_.get(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
          setsockopt(fd_.get(), IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) ||
          connect(fd_.get(), reinterpret_cast<sockaddr*>(&addr), sizeof(addr))) {
        Close();
        return false;
      }
      const auto size = config_.visible_rect().size();
      uint32_t header[] = {htonl(0x554d5631), htonl(4), htonl(size.width()),
                           htonl(size.height()), htonl(30), htonl(1000000)};
      uint32_t len = 0;
      uint8_t name[256];
      if (!Write(base::as_bytes(base::span(header))) || !ReadInt(len) ||
          !len || len > sizeof(name) || !Read(base::span(name).first(len))) {
        Close();
        return false;
      }
      return true;
    }

    std::optional<Frames> Decode(scoped_refptr<DecoderBuffer> buffer) {
      bool eos = buffer->end_of_stream();
      if (!fd_.is_valid()) {
        if (eos) return Frames{};
        if (!buffer->is_key_frame() || !Open(config_)) return std::nullopt;
      }
      size_t length = eos ? 0 : buffer->size();
      if (!eos && (!length || length > 4 * 1024 * 1024 || buffer->decrypt_config()))
        return std::nullopt;
      uint32_t len = htonl(length);
      if (!Write(base::byte_span_from_ref(len))) return std::nullopt;
      if (!eos) {
        uint64_t pts = htobe64(buffer->timestamp().InMicroseconds());
        if (!Write(base::byte_span_from_ref(pts)) || !Write(buffer->subspan(0, length)))
          return std::nullopt;
      }
      Frames frames;
      const auto size = config_.visible_rect().size();
      while (ReadInt(len)) {
        if (!len) {
          if (eos) Close();
          return frames;
        }
        uint64_t pts = 0;
        if (frames.size() >= 32 || len != static_cast<uint32_t>(size.GetArea() * 3 / 2) ||
            !Read(base::byte_span_from_ref(pts))) return std::nullopt;
        auto frame = VideoFrame::CreateFrame(PIXEL_FORMAT_I420, size, gfx::Rect(size),
            config_.natural_size(), base::Microseconds(static_cast<int64_t>(be64toh(pts))));
        if (!frame) return std::nullopt;
        // MojoVideoDecoderService requires this for platform frames. UMV1
        // accepts only hardware MediaCodec implementations on the host.
        frame->metadata().power_efficient = true;
        frame->set_color_space(config_.color_space_info().ToGfxColorSpace());
        for (size_t plane = 0; plane < 3; ++plane) {
          auto bytes = frame->writable_span(plane);
          size_t cols = size.width() >> (plane != 0);
          size_t rows = size.height() >> (plane != 0);
          if (frame->stride(plane) == cols) {
            if (!Read(bytes.first(cols * rows))) return std::nullopt;
          } else {
            for (size_t row = 0; row < rows; ++row)
              if (!Read(bytes.subspan(row * frame->stride(plane), cols))) return std::nullopt;
          }
        }
        frames.push_back(std::move(frame));
      }
      return std::nullopt;
    }

   private:
    bool Write(base::span<const uint8_t> data) {
      while (!data.empty()) {
        ssize_t n = send(fd_.get(), data.data(), data.size(), MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data = data.subspan(static_cast<size_t>(n));
      }
      return true;
    }
    bool Read(base::span<uint8_t> data) {
      while (!data.empty()) {
        ssize_t n = recv(fd_.get(), data.data(), data.size(), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        data = data.subspan(static_cast<size_t>(n));
      }
      return true;
    }
    bool ReadInt(uint32_t& n) {
      if (!Read(base::byte_span_from_ref(n))) return false;
      n = ntohl(n);
      return true;
    }
    base::ScopedFD fd_;
    VideoDecoderConfig config_;
  };

 public:
  static bool Enabled() {
    const char* mode = std::getenv("UML_MEDIACODEC");
    return mode && std::string_view(mode) == "1";
  }
  static SupportedVideoDecoderConfig Supported() {
    return {H264PROFILE_BASELINE, H264PROFILE_HIGH, gfx::Size(64, 64),
            gfx::Size(1920, 1088), false, false};
  }
  bool IsPlatformDecoder() const override { return true; }
  VideoDecoderType GetDecoderType() const override { return VideoDecoderType::kMediaCodec; }
  bool NeedsBitstreamConversion() const override { return true; }
  void Initialize(const VideoDecoderConfig& config, bool low_delay, CdmContext*,
                  InitCB cb, const OutputCB& output, const WaitingCB&) override {
    stream_.AsyncCall(&Stream::Close);
    auto size = config.visible_rect().size();
    if (low_delay || !config.IsValidConfig() || !Supported().Matches(config) ||
        config.profile() == H264PROFILE_EXTENDED || size.height() < 64 || size.width() < 64 ||
        size.height() > 1080 || ((size.width() | size.height()) & 1)) {
      std::move(cb).Run(DecoderStatus::Codes::kUnsupportedConfig);
      return;
    }
    output_ = output;
    stream_.AsyncCall(&Stream::Open).WithArgs(config).Then(base::BindOnce(
        [](InitCB cb, bool ok) {
          std::move(cb).Run(ok ? DecoderStatus::Codes::kOk : DecoderStatus::Codes::kFailedToCreateDecoder);
        }, std::move(cb)));
  }
  void Decode(scoped_refptr<DecoderBuffer> buffer, DecodeCB cb) override {
    stream_.AsyncCall(&Stream::Decode).WithArgs(std::move(buffer)).Then(base::BindOnce(
        [](base::WeakPtr<UmlVideoDecoder> owner, DecodeCB cb, std::optional<Frames> frames) {
          if (!owner) return;
          if (frames) {
            auto output = owner->output_;
            for (auto& frame : *frames) {
              if (!owner) return;
              output.Run(std::move(frame));
            }
          } else {
            owner->stream_.AsyncCall(&Stream::Close);
          }
          std::move(cb).Run(frames ? DecoderStatus::Codes::kOk : DecoderStatus::Codes::kFailed);
        }, weak_.GetWeakPtr(), std::move(cb)));
  }
  void Reset(base::OnceClosure cb) override {
    stream_.AsyncCall(&Stream::Close).Then(std::move(cb));
  }

 private:
  OutputCB output_;
  base::SequenceBound<Stream> stream_{base::ThreadPool::CreateSequencedTaskRunner(
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE})};
  base::WeakPtrFactory<UmlVideoDecoder> weak_{this};
};
}  // namespace media
#endif
