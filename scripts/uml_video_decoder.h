// Linux Chromium 156 GPU media service. Renderer processes never open sockets.
#ifndef MEDIA_MOJO_SERVICES_UML_VIDEO_DECODER_H_
#define MEDIA_MOJO_SERVICES_UML_VIDEO_DECODER_H_

#include <arpa/inet.h>
#include <endian.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <algorithm>
#include <array>
#include "base/time/time.h"
#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/single_thread_task_runner.h"
#include "gpu/ipc/service/command_buffer_stub.h"
#include "gpu/ipc/service/gpu_channel.h"
#include "gpu/ipc/service/gpu_channel_shared_image_interface.h"
#include "base/task/thread_pool.h"
#include "base/threading/sequence_bound.h"
#include "media/base/decoder_buffer.h"
#include "media/base/supported_video_decoder_config.h"
#include "media/base/video_decoder.h"
#include "media/base/video_frame.h"

namespace media {

class UmlVideoDecoder final : public VideoDecoder {
  using Frames = std::vector<scoped_refptr<VideoFrame>>;
  using GetStub = base::RepeatingCallback<gpu::CommandBufferStub*()>;
  using Ticket = std::array<unsigned char, 16>;
  // Only this sequence can touch the codec stream. Reset fences all older
  // decode callbacks, then releases the bridge until the next keyframe.
  class Stream {
   public:
    Stream(scoped_refptr<base::SingleThreadTaskRunner> gpu_runner, GetStub get_stub)
        : gpu_runner_(std::move(gpu_runner)), get_stub_(std::move(get_stub)) {}
    ~Stream() { Close(); }
    void Close() {
      if (fd_.is_valid() && diagnostics_ && outputs_)
        std::fprintf(stderr, "UML-MediaCodec mode=%u frames=%u shared=%u pixel_bytes=%llu\n",
                     ahb_ ? 6u : 4u, outputs_, ahb_ ? outputs_ : 0u,
                     static_cast<unsigned long long>(pixel_bytes_));
      ReportTimings();
      fd_.reset();
      outputs_ = 0;
      pixel_bytes_ = 0;
    }
    bool Open(VideoDecoderConfig config) {
      Close();
      config_ = std::move(config);
      diagnostics_ = Flag("UML_MEDIACODEC_STATS");
      if (Flag("UML_MEDIACODEC_AHB") && !disable_ahb_) {
        if (Import(std::nullopt, nullptr) && Connect(true)) return true;
        // No input queued yet. A missing ANGLE hook or an older host can
        // safely retry the same stream with the established I420 protocol.
        disable_ahb_ = true;
        if (diagnostics_) std::fprintf(stderr, "UML-MediaCodec AHB unavailable\n");
      }
      return Connect(false);
    }
    bool Connect(bool ahb) {
      ahb_ = ahb;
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
      uint32_t header[] = {htonl(0x554d5631), htonl(ahb ? 6 : 4), htonl(size.width()),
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
        if (frames.size() >= 32 || len != (ahb_ ? sizeof(Ticket) :
            static_cast<size_t>(size.GetArea() * 3 / 2)) ||
            !Read(base::byte_span_from_ref(pts))) return std::nullopt;
        const auto timestamp = base::Microseconds(static_cast<int64_t>(be64toh(pts)));
        if (ahb_) {
          Ticket ticket{};
          scoped_refptr<gpu::ClientSharedImage> image;
          // Consume before asking for the next ticket. An EOS flush can
          // return more frames than the host ImageReader has spare slots.
          if (!Read(ticket) || !Import(ticket, &image)) {
            disable_ahb_ = true;
            if (diagnostics_) std::fprintf(stderr, "UML-MediaCodec AHB import failed\n");
            return std::nullopt;
          }
          auto release = base::BindOnce(
              [](scoped_refptr<gpu::ClientSharedImage> owner, const gpu::SyncToken& token) {
                owner->UpdateDestructionSyncToken(token);
              }, image);
          auto frame = VideoFrame::WrapSharedImage(PIXEL_FORMAT_ABGR, image,
              image->creation_sync_token(), std::move(release), gfx::Rect(size),
              config_.natural_size(), timestamp);
          if (!frame) return std::nullopt;
          // The Android shader has already sampled the YUV image into RGB.
          frame->metadata().power_efficient = true;
          frame->metadata().read_lock_fences_enabled = true;
          frames.push_back(std::move(frame));
          ++outputs_;
          continue;
        }
        auto frame = VideoFrame::CreateFrame(PIXEL_FORMAT_I420, size, gfx::Rect(size),
            config_.natural_size(), timestamp);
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
        ++outputs_;
        pixel_bytes_ += len;
      }
      return std::nullopt;
    }

   private:
    static bool Flag(const char* key) {
      const char* value = std::getenv(key);
      return value && std::string_view(value) == "1";
    }
    // Non-overlapping windows on the decoder sequence. Only successful
    // ticket imports count, never capability probes or timed-out tasks.
    struct Timings {
      std::array<int64_t, 600> queue, shared, total;
      size_t count = 0;
    };
    std::unique_ptr<Timings> timings_;
    void ReportTimings() {
      if (!timings_ || !timings_->count) return;
      const size_t n = timings_->count;
      auto p95 = [n](auto& values) {
        auto pos = values.begin() + (95 * n - 1) / 100;
        std::nth_element(values.begin(), pos, values.begin() + n);
        return static_cast<long long>(*pos);
      };
      std::fprintf(stderr, "UML-Import p95_us n=%zu queue=%lld shared=%lld total=%lld\n",
                   n, p95(timings_->queue), p95(timings_->shared), p95(timings_->total));
      timings_->count = 0;
    }
    struct ImportResult {
      base::TimeTicks posted, started, imported;
      base::WaitableEvent ready;
      scoped_refptr<gpu::ClientSharedImage> image;
      bool ok = false;
    };
    // Only the dedicated MayBlock sequence waits. A queued task owns its
    // result and callback independently, even if the timeout or reset wins.
    bool Import(std::optional<Ticket> ticket, scoped_refptr<gpu::ClientSharedImage>* out) {
      if (!gpu_runner_ || !get_stub_ || gpu_runner_->BelongsToCurrentThread()) return false;
      using Pending = base::RefCountedData<ImportResult>;
      auto pending = base::MakeRefCounted<Pending>();
      if (ticket && diagnostics_) pending->data.posted = base::TimeTicks::Now();
      if (!gpu_runner_->PostTask(FROM_HERE, base::BindOnce(
              [](GetStub get_stub, gfx::Size size, std::optional<Ticket> key,
                 scoped_refptr<Pending> result) {
                const bool measure = !result->data.posted.is_null();
                if (measure) result->data.started = base::TimeTicks::Now();
                auto* stub = get_stub.Run();
                auto* shared = stub ? stub->channel()->shared_image_stub() : nullptr;
                if (shared && shared->shared_image_interface()) {
                  result->data.ok = shared->shared_image_interface()->ImportUmlVideo(
                      size, key ? key->data() : nullptr, key ? &result->data.image : nullptr);
                }
                if (measure) result->data.imported = base::TimeTicks::Now();
                result->data.ready.Signal();
              }, get_stub_, config_.visible_rect().size(), ticket, pending))) return false;
      if (!pending->data.ready.TimedWait(base::Seconds(4)) || !pending->data.ok) return false;
      const auto& sample = pending->data;
      if (!sample.posted.is_null() && sample.image) {
        auto finished = base::TimeTicks::Now();
        if (!timings_) timings_ = std::make_unique<Timings>();
        size_t i = timings_->count++;
        timings_->queue[i] = (sample.started - sample.posted).InMicroseconds();
        timings_->shared[i] = (sample.imported - sample.started).InMicroseconds();
        timings_->total[i] = (finished - sample.posted).InMicroseconds();
        if (timings_->count == timings_->queue.size()) ReportTimings();
      }
      if (out) *out = std::move(pending->data.image);
      return !out || !!*out;
    }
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
    scoped_refptr<base::SingleThreadTaskRunner> gpu_runner_;
    GetStub get_stub_;
    bool ahb_ = false;
    bool disable_ahb_ = false;
    bool diagnostics_ = false;
    unsigned outputs_ = 0;
    uint64_t pixel_bytes_ = 0;
    base::ScopedFD fd_;
    VideoDecoderConfig config_;
  };

 public:
  UmlVideoDecoder(scoped_refptr<base::SingleThreadTaskRunner> gpu_runner, GetStub get_stub)
      : stream_(base::ThreadPool::CreateSequencedTaskRunner(
            {base::MayBlock(), base::WithBaseSyncPrimitives(), base::TaskPriority::USER_VISIBLE}),
            std::move(gpu_runner), std::move(get_stub)) {}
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
  base::SequenceBound<Stream> stream_;
  base::WeakPtrFactory<UmlVideoDecoder> weak_{this};
};
}  // namespace media
#endif
