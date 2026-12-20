// Linux Chromium 156 GPU media service. Renderer processes never open sockets.
#ifndef MEDIA_MOJO_SERVICES_UML_VIDEO_DECODER_H_
#define MEDIA_MOJO_SERVICES_UML_VIDEO_DECODER_H_

#include <arpa/inet.h>
#include <endian.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include "gpu/command_buffer/service/scheduler.h"
#include "base/task/bind_post_task.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include "base/hash/hash.h"
#include "base/time/time.h"
#include "base/threading/platform_thread.h"
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>

#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/synchronization/lock.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/single_thread_task_runner.h"
#include "gpu/ipc/service/command_buffer_stub.h"
#include "gpu/ipc/service/gpu_channel.h"
#include "gpu/command_buffer/service/shared_context_state.h"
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
      pool_.reset();
      fd_.reset();
      outputs_ = 0;
      pixel_bytes_ = 0;
    }
    bool Open(VideoDecoderConfig config, bool live) {
      live_ = live;
      if (trace_) {
        static std::atomic<unsigned> next{0};
        stream_id_ = ++next;
      }
      Close();
      config_ = std::move(config);
      diagnostics_ = Flag("UML_MEDIACODEC_STATS");
      if (Flag("UML_MEDIACODEC_AHB") && Probe()) {
        if (Connect(true)) { pool_ = base::MakeRefCounted<Pool>(); return true; }
        // Both modes need the same hardware slot. Busy is not a missing
        // AHB capability, and a failed handshake must never poison a reset.
        if (busy_) return false;
        if (diagnostics_) std::fprintf(stderr, "UML-MediaCodec AHB unavailable for this stream\n");
      }
      return !live_ && Connect(false);
    }
    bool Connect(bool ahb) {
      busy_ = false;
      if (Handshake(ahb)) return true;
      if (!retiring_) return false;
      // A closing decoder may still be retiring the last texture lease.
      // Retry once on this blocking worker, never on the GPU sequence.
      base::PlatformThread::Sleep(base::Milliseconds(30));
      return Handshake(ahb);
    }
    bool Handshake(bool ahb) {
      retiring_ = false;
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
                           htonl(size.height()), htonl(ahb ? 60 : 30), htonl(1000000)};
      uint32_t len = 0;
      uint8_t name[256];
      if (!Write(base::as_bytes(base::span(header))) || !ReadInt(len) ||
          !len || len > sizeof(name) || !Read(base::span(name).first(len))) {
        retiring_ = len == 0xfffffffeu;
        busy_ = retiring_ || len == 0xffffffffu;
        if (diagnostics_ && busy_)
          std::fprintf(stderr, "UML-Decoder busy retiring=%d\n", retiring_);
        Close();
        return false;
      }
      if (diagnostics_) std::fprintf(stderr, "UML-Decoder live=%d mode=%d batching=%d\n",
                                     live_, ahb ? 6 : 4, coalesce_);
      return true;
    }

    using Done = base::OnceCallback<void(std::optional<Frames>)>;
    // The stream thread can queue the next access unit while GPU imports run.
    // Receipt order (including empty responses, failures and reset) is preserved
    // by posting completion behind the last import on the same GPU sequence.
    void Decode(scoped_refptr<DecoderBuffer> buffer, Done done) {
      auto batch = base::MakeRefCounted<Batch>();
      bool ok = ReadBatch(std::move(buffer), batch);
      Enqueue(base::BindOnce(
          [](Done done, scoped_refptr<Batch> batch, bool ok) {
            if (!ok || batch->data.failed) std::move(done).Run(std::nullopt);
            else std::move(done).Run(std::move(batch->data.frames));
          }, std::move(done), std::move(batch), ok));
    }
    void Reset(base::OnceClosure cb) {
      Close();
      Enqueue(std::move(cb));
    }

   private:
    // Keep a single drain scheduled through reposts. New arrivals append
    // behind the snapshot, including reset and end-of-stream callbacks.
    struct PendingWork {
      base::Lock lock;
      bool scheduled GUARDED_BY(lock) = false;
      std::deque<base::OnceClosure> tasks GUARDED_BY(lock);
      const bool bounded = Flag("UML_VIDEO_BOUNDED_IMPORT");
    };
    using Queue = base::RefCountedData<PendingWork>;
    const scoped_refptr<Queue> work_ = base::MakeRefCounted<Queue>();
    const bool coalesce_ = !Flag("UML_VIDEO_SERIAL_IMPORT");
    const bool trace_ = Flag("UML_VIDEO_TRACE");
    unsigned stream_id_ = 0;
    static bool Schedule(scoped_refptr<Queue> work,
                         scoped_refptr<base::SingleThreadTaskRunner> runner) {
      if (runner->PostTask(FROM_HERE, base::BindOnce(&Stream::Drain, work, runner)))
        return true;
      std::deque<base::OnceClosure> rejected;
      base::AutoLock guard(work->data.lock);
      rejected.swap(work->data.tasks);
      work->data.scheduled = false;
      return false;
    }
    static void Drain(scoped_refptr<Queue> work,
                      scoped_refptr<base::SingleThreadTaskRunner> runner) {
      std::deque<base::OnceClosure> ready;
      {
        base::AutoLock guard(work->data.lock);
        auto& tasks = work->data.tasks;
        if (work->data.bounded && tasks.size() > 4) {
          // Bound all closures, including empty completions, not only imports.
          for (int i = 0; i < 4; ++i) {
            ready.push_back(std::move(tasks.front()));
            tasks.pop_front();
          }
        } else {
          ready.swap(tasks);
        }
      }
      for (auto& run : ready) std::move(run).Run();
      {
        base::AutoLock guard(work->data.lock);
        if (work->data.tasks.empty()) {
          work->data.scheduled = false;
          return;
        }
      }
      Schedule(std::move(work), std::move(runner));
    }
    bool Enqueue(base::OnceClosure task) {
      if (!coalesce_) return gpu_runner_->PostTask(FROM_HERE, std::move(task));
      {
        base::AutoLock guard(work_->data.lock);
        work_->data.tasks.push_back(std::move(task));
        if (work_->data.scheduled) return true;
        work_->data.scheduled = true;
      }
      return Schedule(work_, gpu_runner_);
    }
    struct Decoded { Frames frames; bool failed = false; };
    using Batch = base::RefCountedData<Decoded>;
    bool ReadBatch(scoped_refptr<DecoderBuffer> buffer, scoped_refptr<Batch> batch) {
      bool eos = buffer->end_of_stream();
      if (!fd_.is_valid()) {
        if (eos) return true;
        if (!buffer->is_key_frame() || !Open(config_, live_)) return false;
      }
      size_t length = eos ? 0 : buffer->size();
      if (!eos && (!length || length > 4 * 1024 * 1024 || buffer->decrypt_config()))
        return false;
      uint32_t len = htonl(length);
      if (eos) {
        if (!Write(base::byte_span_from_ref(len))) return false;
      } else {
        uint64_t pts = htobe64(buffer->timestamp().InMicroseconds());
        auto bytes = buffer->subspan(0, length);
        iovec parts[] = {{&len, sizeof(len)}, {&pts, sizeof(pts)},
                         {const_cast<uint8_t*>(bytes.data()), length}};
        msghdr msg{};
        msg.msg_iov = parts;
        msg.msg_iovlen = 3;
        ssize_t n;
        do { n = sendmsg(fd_.get(), &msg, MSG_NOSIGNAL); } while (n < 0 && errno == EINTR);
        if (n <= 0) return false;
        size_t sent = static_cast<size_t>(n);
        for (auto span : {base::span<const uint8_t>(base::byte_span_from_ref(len)),
                          base::span<const uint8_t>(base::byte_span_from_ref(pts)),
                          base::span<const uint8_t>(bytes)}) {
          size_t skip = std::min(sent, span.size());
          if (!Write(span.subspan(skip))) return false;
          sent -= skip;
        }
      }
      unsigned count = 0;
      const auto size = config_.visible_rect().size();
      while (ReadInt(len)) {
        if (!len) {
          if (eos) Close();
          return true;
        }
        uint64_t pts = 0;
        if (count++ >= 32 || len != (ahb_ ? sizeof(Ticket) :
            static_cast<size_t>(size.GetArea() * 3 / 2)) ||
            !Read(base::byte_span_from_ref(pts))) return false;
        const auto timestamp = base::Microseconds(static_cast<int64_t>(be64toh(pts)));
        if (ahb_) {
          Ticket ticket{};
          if (!Read(ticket)) return false;
          // A producer can flush the ticket before the end-of-batch marker.
          // Start import immediately, even when this is the only picture.
          if (!Enqueue(base::BindOnce(&Stream::ImportFrame, get_stub_, pool_, batch, size,
                                      config_.natural_size(), ticket, timestamp,
                                      stream_id_, outputs_ + 1,
                                      (diagnostics_ || trace_) ? base::TimeTicks::Now() : base::TimeTicks())))
            return false;
          ++outputs_;
          continue;
        }
        auto frame = VideoFrame::CreateFrame(PIXEL_FORMAT_I420, size, gfx::Rect(size),
            config_.natural_size(), timestamp);
        if (!frame) return false;
        // MojoVideoDecoderService requires this for platform frames. UMV1
        // accepts only hardware MediaCodec implementations on the host.
        frame->metadata().power_efficient = true;
        frame->set_color_space(config_.color_space_info().ToGfxColorSpace());
        for (size_t plane = 0; plane < 3; ++plane) {
          auto bytes = frame->writable_span(plane);
          size_t cols = size.width() >> (plane != 0);
          size_t rows = size.height() >> (plane != 0);
          if (frame->stride(plane) == cols) {
            if (!Read(bytes.first(cols * rows))) return false;
          } else {
            plane_.resize(rows * cols);
            if (!Read(base::span(plane_))) return false;
            auto packed = base::span(plane_);
            for (size_t row = 0; row < rows; ++row)
              bytes.subspan(row * frame->stride(plane), cols).copy_from(packed.subspan(row * cols, cols));
          }
        }
        batch->data.frames.push_back(std::move(frame));
        ++outputs_;
        pixel_bytes_ += len;
      }
      return false;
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
      unsigned late = 0;
      size_t count = 0;
    };

    static void ReportTimings(Timings* timings_) {
      if (!timings_ || !timings_->count) return;
      const size_t n = timings_->count;
      auto p95 = [n](auto& values) {
        auto pos = values.begin() + (95 * n - 1) / 100;
        std::nth_element(values.begin(), pos, values.begin() + n);
        return static_cast<long long>(*pos);
      };
      std::fprintf(stderr, "UML-Import p95_us n=%zu queue=%lld shared=%lld total=%lld\n",
                   n, p95(timings_->queue), p95(timings_->shared), p95(timings_->total));
      std::fprintf(stderr, "UML-Import over_16667us=%u\n", timings_->late);
      timings_->late = 0;
      timings_->count = 0;
    }
    struct PoolData {
      std::vector<scoped_refptr<gpu::ClientSharedImage>> idle;
      Timings stats{};
      unsigned reused = 0;
    };
    using Pool = base::RefCountedData<PoolData>;
    scoped_refptr<Pool> pool_;
    static void Recycle(GetStub get_stub, scoped_refptr<Pool> pool,
                        scoped_refptr<gpu::ClientSharedImage> image, const gpu::SyncToken& token,
                        bool lost) {
      if (token.HasData()) image->UpdateDestructionSyncToken(token);
      if (lost || (token.HasData() && !token.verified_flush())) return;
      auto* stub = get_stub.Run();
      if (!stub) return;
      auto* shared = stub->channel()->shared_image_stub();
      if (!shared || !shared->shared_context_state() ||
          shared->shared_context_state()->context_lost()) return;
      if (!token.HasData()) {
        if (pool->data.idle.size() < 12) pool->data.idle.push_back(std::move(image));
        return;
      }
      stub->channel()->scheduler()->ScheduleTask(gpu::Scheduler::Task(
          shared->sequence(), base::BindOnce([](scoped_refptr<Pool> pool,
                                      scoped_refptr<gpu::ClientSharedImage> image) {
            if (pool->data.idle.size() < 12) pool->data.idle.push_back(std::move(image));
          }, std::move(pool), std::move(image)), std::vector<gpu::SyncToken>{token}));
    }
    static void ImportFrame(GetStub get_stub, scoped_refptr<Pool> pool, scoped_refptr<Batch> batch,
                            gfx::Size size, gfx::Size natural, Ticket key, base::TimeDelta timestamp,
                            unsigned stream, unsigned seq, base::TimeTicks posted) {
      auto start = base::TimeTicks::Now();
      auto* stub = get_stub.Run();
      auto* shared = stub ? stub->channel()->shared_image_stub() : nullptr;
      auto& data = pool->data;
      scoped_refptr<gpu::ClientSharedImage> image;
      if (!shared || !shared->shared_context_state() ||
          shared->shared_context_state()->context_lost()) {
        batch->data.failed = true;
        return;
      }
      if (!data.idle.empty()) {
        image = std::move(data.idle.back());
        data.idle.pop_back();
        ++data.reused;
      }
      if (!shared->shared_image_interface() ||
          !shared->shared_image_interface()->ImportUmlVideo(size, key.data(), &image)) {
        batch->data.failed = true;
        return;
      }
      auto release = base::BindPostTaskToCurrentDefault(
          base::BindOnce(&Stream::Recycle, get_stub, pool, image));
      auto frame = VideoFrame::WrapSharedImage(PIXEL_FORMAT_ABGR, image,
          image->creation_sync_token(), {}, gfx::Rect(size), natural, timestamp);
      if (!frame) { batch->data.failed = true; return; }
      frame->SetReleaseMailboxCB(std::move(release));
      frame->metadata().power_efficient = true;
      frame->metadata().read_lock_fences_enabled = true;
      batch->data.frames.push_back(std::move(frame));
      if (!posted.is_null()) {
        auto end = base::TimeTicks::Now();
        if (stream) {
          std::fprintf(stderr, "UML-Frame %d %u %u %lld %u %lld %lld %lld\n",
              getpid(), stream, seq, static_cast<long long>(timestamp.InMicroseconds()),
              base::PersistentHash(base::as_byte_span(image->mailbox().name)),
              static_cast<long long>(posted.since_origin().InMicroseconds()),
              static_cast<long long>(start.since_origin().InMicroseconds()),
              static_cast<long long>(end.since_origin().InMicroseconds()));
        }
        auto& stats = data.stats;
        size_t i = stats.count++;
        stats.queue[i] = (start - posted).InMicroseconds();
        stats.shared[i] = (end - start).InMicroseconds();
        stats.total[i] = (end - posted).InMicroseconds();
        if (stats.total[i] > 16667) ++stats.late;
        if (stats.count == stats.queue.size()) {
          ReportTimings(&stats);
          std::fprintf(stderr, "UML-Import reused=%u\n", data.reused);
        }
      }
    }
    // Only the one-time capability probe waits on the MayBlock sequence.
    bool Probe() {
      if (!gpu_runner_ || !get_stub_ || gpu_runner_->BelongsToCurrentThread()) return false;
      struct Result { base::WaitableEvent ready; bool ok = false; };
      using Pending = base::RefCountedData<Result>;
      auto pending = base::MakeRefCounted<Pending>();
      if (!gpu_runner_->PostTask(FROM_HERE, base::BindOnce(
              [](GetStub get_stub, scoped_refptr<Pending> result) {
                auto* stub = get_stub.Run();
                auto* shared = stub ? stub->channel()->shared_image_stub() : nullptr;
                if (shared && shared->shared_image_interface())
                  result->data.ok = shared->shared_image_interface()->ImportUmlVideo(
                      gfx::Size(), nullptr, nullptr);
                result->data.ready.Signal();
              }, get_stub_, pending))) return false;
      return pending->data.ready.TimedWait(base::Seconds(4)) && pending->data.ok;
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
    bool live_ = false;
    bool ahb_ = false;
    bool busy_ = false;
    bool retiring_ = false;
    bool diagnostics_ = false;
    unsigned outputs_ = 0;
    std::vector<uint8_t> plane_;
    uint64_t pixel_bytes_ = 0;
    base::ScopedFD fd_;
    VideoDecoderConfig config_;
  };

 public:
  UmlVideoDecoder(scoped_refptr<base::SingleThreadTaskRunner> gpu_runner, GetStub get_stub)
      : stream_(base::ThreadPool::CreateSequencedTaskRunner(
            {base::MayBlock(), base::WithBaseSyncPrimitives(), base::TaskPriority::USER_BLOCKING}),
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
  int GetMaxDecodeRequests() const override { return 4; }
  bool NeedsBitstreamConversion() const override { return true; }
  void Initialize(const VideoDecoderConfig& config, bool low_delay, CdmContext*,
                  InitCB cb, const OutputCB& output, const WaitingCB&) override {
    stream_.AsyncCall(&Stream::Close);
    auto size = config.visible_rect().size();
    // MSE fMP4 without a declared duration is classified as live even
    // for recorded clips. Only offer the texture path to such streams.
    const char* ahb = std::getenv("UML_MEDIACODEC_AHB");
    if ((low_delay && (!ahb || std::string_view(ahb) != "1")) ||
        !config.IsValidConfig() || !Supported().Matches(config) ||
        config.profile() == H264PROFILE_EXTENDED || size.height() < 64 || size.width() < 64 ||
        size.height() > 1080 || ((size.width() | size.height()) & 1)) {
      std::move(cb).Run(DecoderStatus::Codes::kUnsupportedConfig);
      return;
    }
    output_ = output;
    stream_.AsyncCall(&Stream::Open).WithArgs(config, low_delay).Then(base::BindOnce(
        [](InitCB cb, bool ok) {
          std::move(cb).Run(ok ? DecoderStatus::Codes::kOk : DecoderStatus::Codes::kFailedToCreateDecoder);
        }, std::move(cb)));
  }
  void Decode(scoped_refptr<DecoderBuffer> buffer, DecodeCB cb) override {
    stream_.AsyncCall(&Stream::Decode).WithArgs(std::move(buffer),
        base::BindPostTaskToCurrentDefault(base::BindOnce(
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
        }, weak_.GetWeakPtr(), std::move(cb))));
  }
  void Reset(base::OnceClosure cb) override {
    stream_.AsyncCall(&Stream::Reset).WithArgs(base::BindPostTaskToCurrentDefault(std::move(cb)));
  }

 private:
  OutputCB output_;
  base::SequenceBound<Stream> stream_;
  base::WeakPtrFactory<UmlVideoDecoder> weak_{this};
};
}  // namespace media
#endif
