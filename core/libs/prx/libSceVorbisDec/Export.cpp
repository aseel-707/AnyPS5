#include "prx/libSceVorbisDec/include/Api.hpp"
#include "prx/libSceVorbisDec/include/GuestVorbisFile.hpp"
#include "prx/libc/include/General.hpp"

#include <vorbis/vorbisfile.h>

#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace VorbisDec;

extern "C" {
int anyps5_ov_test_open64(OggVorbis_File* vf, ogg_int64_t (*tell64)(void*));
ogg_int64_t anyps5_ov_bitrate64(OggVorbis_File* vf, int link);
ogg_int64_t anyps5_ov_bitrate_instant64(OggVorbis_File* vf);
}

static_assert(sizeof(vorbis_comment) == sizeof(GuestComment));
static_assert(offsetof(vorbis_comment, user_comments) == offsetof(GuestComment, user_comments));
static_assert(offsetof(vorbis_comment, comment_lengths) == offsetof(GuestComment, comment_lengths));
static_assert(offsetof(vorbis_comment, comments) == offsetof(GuestComment, comments));
static_assert(offsetof(vorbis_comment, vendor) == offsetof(GuestComment, vendor));
static_assert(SEEK_SET == 0 && SEEK_CUR == 1 && SEEK_END == 2);

namespace {

constexpr int MinDecodePriority = 20;
constexpr int DefaultDecodePriority = 40;
constexpr int MaxDecodePriority = 100;

struct Handle {
    OggVorbis_File file{};
    void* datasource = nullptr;
    GuestCallbacks callbacks{};
    std::vector<GuestInfo> infos;
    std::atomic<int> decodePriority{DefaultDecodePriority};
    std::atomic<int> lastDecodeError{0};

    ~Handle() {
        file.datasource = nullptr;
        ov_clear(&file);
    }
};

bool CopyOutPreserveErrno(void* dst, const void* src, std::size_t bytes) {
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(dst, src, bytes);
    errno = savedErrno;
    return ok;
}

template <typename TResult>
TResult RecordDecodeResult(Handle& handle, TResult result) {
    handle.lastDecodeError.store(result < 0 ? static_cast<int>(result) : 0, std::memory_order_relaxed);
    return result;
}

class DecodeScheduler {
    struct Waiter {
        int priority = DefaultDecodePriority;
        std::uint64_t sequence = 0;
        bool granted = false;
        std::condition_variable ready;
    };

    std::mutex mutex;
    bool busy = false;
    std::uint64_t nextSequence = 0;
    std::vector<Waiter*> waiters;

public:
    void Acquire(int priority) {
        std::unique_lock lock(mutex);
        if (!busy && waiters.empty()) {
            busy = true;
            return;
        }
        Waiter waiter;
        waiter.priority = priority;
        waiter.sequence = nextSequence++;
        waiters.push_back(&waiter);
        waiter.ready.wait(lock, [&] { return waiter.granted; });
    }

    void Release() {
        const std::lock_guard lock(mutex);
        if (waiters.empty()) {
            busy = false;
            return;
        }
        auto best = waiters.begin();
        for (auto it = std::next(best); it != waiters.end(); ++it) {
            if ((*it)->priority > (*best)->priority ||
                ((*it)->priority == (*best)->priority && (*it)->sequence < (*best)->sequence)) {
                best = it;
            }
        }
        Waiter* winner = *best;
        waiters.erase(best);
        winner->granted = true;
        winner->ready.notify_one();
    }
};

DecodeScheduler& Scheduler() {
    static auto* scheduler = new DecodeScheduler;
    return *scheduler;
}

class DecodeSlot {
    bool owned = false;

    static std::uint32_t& ActiveDepth() {
        thread_local std::uint32_t depth = 0;
        return depth;
    }

public:
    explicit DecodeSlot(int priority) {
        auto& depth = ActiveDepth();
        if (depth == 0) {
            Scheduler().Acquire(priority);
            owned = true;
        }
        ++depth;
    }

    ~DecodeSlot() {
        auto& depth = ActiveDepth();
        --depth;
        if (owned) Scheduler().Release();
    }

    DecodeSlot(const DecodeSlot&) = delete;
    DecodeSlot& operator=(const DecodeSlot&) = delete;
};

struct Table {
    std::mutex mutex;
    std::unordered_map<const void*, std::shared_ptr<Handle>> handles;
};

Table& Handles() {
    static auto* table = new Table;
    return *table;
}

std::shared_ptr<Handle> Find(const void* vf) {
    auto& table = Handles();
    const std::lock_guard lock(table.mutex);
    const auto found = table.handles.find(vf);
    return found == table.handles.end() ? nullptr : found->second;
}

std::shared_ptr<Handle> Take(const void* vf) {
    auto& table = Handles();
    const std::lock_guard lock(table.mutex);
    const auto found = table.handles.find(vf);
    if (found == table.handles.end()) return nullptr;
    auto handle = std::move(found->second);
    table.handles.erase(found);
    return handle;
}

void Store(const void* vf, std::shared_ptr<Handle> handle) {
    auto& table = Handles();
    const std::lock_guard lock(table.mutex);
    table.handles[vf] = std::move(handle);
}

void SyncInfos(Handle& handle) {
    for (std::size_t link = 0; link < handle.infos.size(); ++link) {
        const vorbis_info& info = handle.file.vi[link];
        handle.infos[link] = {info.version, info.channels, info.rate, info.bitrate_upper, info.bitrate_nominal, info.bitrate_lower, info.bitrate_window, info.codec_setup};
    }
}

void RequireFile(const void* vf, const char* function) {
    if (!vf) throw std::invalid_argument(std::string(function) + ": a null OggVorbis_File is not implemented");
}

template <typename TCall>
auto WithHandle(const void* vf, const char* function, TCall call) {
    RequireFile(vf, function);
    if (const std::shared_ptr<Handle> handle = Find(vf)) {
        const auto result = call(*handle);
        SyncInfos(*handle);
        return result;
    }
    Handle closed;
    return call(closed);
}

template <typename TCall>
auto WithDecode(const void* vf, const char* function, TCall call) {
    RequireFile(vf, function);
    if (const std::shared_ptr<Handle> handle = Find(vf)) {
        const DecodeSlot slot(handle->decodePriority.load(std::memory_order_relaxed));
        const auto result = RecordDecodeResult(*handle, call(*handle));
        SyncInfos(*handle);
        return result;
    }
    Handle closed;
    return call(closed);
}

std::size_t ReadSource(void* buffer, std::size_t size, std::size_t count, void* source) {
    const auto* handle = static_cast<const Handle*>(source);
    return handle->callbacks.read_func(buffer, size, count, handle->datasource);
}

int SeekSource(void* source, ogg_int64_t offset, int whence) {
    const auto* handle = static_cast<const Handle*>(source);
    return handle->callbacks.seek_func(handle->datasource, offset, whence);
}

int CloseSource(void* source) {
    const auto* handle = static_cast<const Handle*>(source);
    return handle->callbacks.close_func(handle->datasource);
}

ogg_int64_t TellSource(void* source) {
    const auto* handle = static_cast<const Handle*>(source);
    return handle->callbacks.tell_func(handle->datasource);
}

struct FilterContext {
    GuestFilter filter;
    void* param;
};

void RunFilter(float** pcm, long channels, long samples, void* context) {
    const auto* filter = static_cast<const FilterContext*>(context);
    filter->filter(pcm, channels, samples, filter->param);
}

}

extern "C" {

int APS5_VABI sceVorbisDecOpenCallbacks(void* datasource, void* vf, const char* initial, std::int64_t ibytes, GuestCallbacks callbacks) {
    RequireFile(vf, __func__);
    if (initial && (ibytes < std::numeric_limits<long>::min() || ibytes > std::numeric_limits<long>::max())) {
        throw std::runtime_error(std::string(__func__) + ": an initial byte count outside the host long range is not implemented");
    }
    Take(vf).reset();
    auto handle = std::make_shared<Handle>();
    handle->datasource = datasource;
    handle->callbacks = callbacks;
    const ov_callbacks host{
        callbacks.read_func ? ReadSource : nullptr,
        callbacks.seek_func ? SeekSource : nullptr,
        callbacks.close_func ? CloseSource : nullptr,
        nullptr,
    };
    const int headers = ov_test_callbacks(datasource ? handle.get() : nullptr, &handle->file, initial, initial ? static_cast<long>(ibytes) : 0, host);
    if (headers != 0) return headers;
    const int result = anyps5_ov_test_open64(&handle->file, callbacks.tell_func ? TellSource : nullptr);
    if (result != 0) return result;
    handle->infos.resize(static_cast<std::size_t>(handle->file.links));
    SyncInfos(*handle);
    Store(vf, std::move(handle));
    return 0;
}

int APS5_VABI sceVorbisDecClear(void* vf) {
    const std::shared_ptr<Handle> handle = Take(vf);
    if (!handle) {
        Handle closed;
        return ov_clear(&closed.file);
    }
    void* const source = handle->file.datasource;
    handle->file.datasource = nullptr;
    const int result = ov_clear(&handle->file);
    if (source && handle->callbacks.close_func) handle->callbacks.close_func(handle->datasource);
    return result;
}

std::int64_t APS5_VABI sceVorbisDecBitrate(void* vf, int link) {
    return WithHandle(vf, __func__, [&](Handle& handle) -> std::int64_t { return anyps5_ov_bitrate64(&handle.file, link); });
}

std::int64_t APS5_VABI sceVorbisDecBitrateInstant(void* vf) {
    return WithHandle(vf, __func__, [](Handle& handle) -> std::int64_t { return anyps5_ov_bitrate_instant64(&handle.file); });
}

GuestComment* APS5_VABI sceVorbisDecComment(void* vf, int link) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return reinterpret_cast<GuestComment*>(ov_comment(&handle.file, link)); });
}

int APS5_VABI sceVorbisDecCrossLap(void* first, void* second) {
    if (first != second) RequireFile(first, __func__);
    const std::shared_ptr<Handle> from = Find(first);
    if (first != second && from) RequireFile(second, __func__);
    const std::shared_ptr<Handle> to = second == first ? from : Find(second);
    Handle closedFrom;
    Handle closedTo;
    OggVorbis_File* fromFile = from ? &from->file : &closedFrom.file;
    OggVorbis_File* toFile = second == first ? fromFile : to ? &to->file : &closedTo.file;
    const int result = ov_crosslap(fromFile, toFile);
    if (from) {
        RecordDecodeResult(*from, result);
        SyncInfos(*from);
    }
    if (to && to != from) {
        RecordDecodeResult(*to, result);
        SyncInfos(*to);
    }
    return result;
}

int APS5_VABI sceVorbisDecGetDecodePriority(void* vf, int* priority) {
    if (!vf || !priority) return OV_EINVAL;
    const std::shared_ptr<Handle> handle = Find(vf);
    if (!handle) return OV_EINVAL;
    const int value = handle->decodePriority.load(std::memory_order_relaxed);
    if (!CopyOutPreserveErrno(priority, &value, sizeof(value))) return OV_EFAULT;
    return 0;
}

int APS5_VABI sceVorbisDecGetLastDecodeError(void* vf) {
    if (!vf) return OV_EINVAL;
    const std::shared_ptr<Handle> handle = Find(vf);
    if (!handle) return OV_EINVAL;
    return handle->lastDecodeError.load(std::memory_order_relaxed);
}

int APS5_VABI sceVorbisDecHalfrate(void* vf, int flag) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_halfrate(&handle.file, flag)); });
}

int APS5_VABI sceVorbisDecHalfrateP(void* vf) {
    return WithHandle(vf, __func__, [](Handle& handle) { return ov_halfrate_p(&handle.file); });
}

GuestInfo* APS5_VABI sceVorbisDecInfo(void* vf, int link) {
    return WithHandle(vf, __func__, [&](Handle& handle) -> GuestInfo* {
        const vorbis_info* info = ov_info(&handle.file, link);
        return info ? &handle.infos.at(static_cast<std::size_t>(info - handle.file.vi)) : nullptr;
    });
}

int APS5_VABI sceVorbisDecPcmSeek(void* vf, std::int64_t position) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_pcm_seek(&handle.file, position)); });
}

int APS5_VABI sceVorbisDecPcmSeekLap(void* vf, std::int64_t position) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_pcm_seek_lap(&handle.file, position)); });
}

int APS5_VABI sceVorbisDecPcmSeekPage(void* vf, std::int64_t position) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_pcm_seek_page(&handle.file, position)); });
}

int APS5_VABI sceVorbisDecPcmSeekPageLap(void* vf, std::int64_t position) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_pcm_seek_page_lap(&handle.file, position)); });
}

std::int64_t APS5_VABI sceVorbisDecPcmTell(void* vf) {
    return WithHandle(vf, __func__, [](Handle& handle) -> std::int64_t { return ov_pcm_tell(&handle.file); });
}

std::int64_t APS5_VABI sceVorbisDecPcmTotal(void* vf, int link) {
    return WithHandle(vf, __func__, [&](Handle& handle) -> std::int64_t { return ov_pcm_total(&handle.file, link); });
}

int APS5_VABI sceVorbisDecRawSeek(void* vf, std::int64_t position) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_raw_seek(&handle.file, position)); });
}

int APS5_VABI sceVorbisDecRawSeekLap(void* vf, std::int64_t position) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_raw_seek_lap(&handle.file, position)); });
}

std::int64_t APS5_VABI sceVorbisDecRawTell(void* vf) {
    return WithHandle(vf, __func__, [](Handle& handle) -> std::int64_t { return ov_raw_tell(&handle.file); });
}

std::int64_t APS5_VABI sceVorbisDecRawTotal(void* vf, int link) {
    return WithHandle(vf, __func__, [&](Handle& handle) -> std::int64_t { return ov_raw_total(&handle.file, link); });
}

std::int64_t APS5_VABI sceVorbisDecRead(void* vf, char* buffer, int length, int bigEndian, int word, int isSigned, int* bitstream) {
    return WithDecode(vf, __func__, [&](Handle& handle) -> std::int64_t {
        return ov_read(&handle.file, buffer, length, bigEndian, word, isSigned, bitstream);
    });
}

std::int64_t APS5_VABI sceVorbisDecReadFilter(void* vf, char* buffer, int length, int bigEndian, int word, int isSigned, int* bitstream, GuestFilter filter, void* filterParam) {
    FilterContext context{filter, filterParam};
    return WithDecode(vf, __func__, [&](Handle& handle) -> std::int64_t {
        return ov_read_filter(&handle.file, buffer, length, bigEndian, word, isSigned, bitstream, filter ? RunFilter : nullptr, &context);
    });
}

std::int64_t APS5_VABI sceVorbisDecReadFloat(void* vf, float*** pcmChannels, int samples, int* bitstream) {
    return WithDecode(vf, __func__, [&](Handle& handle) -> std::int64_t {
        return ov_read_float(&handle.file, pcmChannels, samples, bitstream);
    });
}

std::int64_t APS5_VABI sceVorbisDecSeekable(void* vf) {
    return WithHandle(vf, __func__, [](Handle& handle) -> std::int64_t { return ov_seekable(&handle.file); });
}

std::int64_t APS5_VABI sceVorbisDecSerialNumber(void* vf, int link) {
    return WithHandle(vf, __func__, [&](Handle& handle) -> std::int64_t { return ov_serialnumber(&handle.file, link); });
}

int APS5_VABI sceVorbisDecSetDecodePriority(void* vf, int priority) {
    if (!vf || priority < MinDecodePriority || priority > MaxDecodePriority) return OV_EINVAL;
    const std::shared_ptr<Handle> handle = Find(vf);
    if (!handle) return OV_EINVAL;
    handle->decodePriority.store(priority, std::memory_order_relaxed);
    return 0;
}

std::int64_t APS5_VABI sceVorbisDecStreams(void* vf) {
    return WithHandle(vf, __func__, [](Handle& handle) -> std::int64_t { return ov_streams(&handle.file); });
}

int APS5_VABI sceVorbisDecTimeSeek(void* vf, double position) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_time_seek(&handle.file, position)); });
}

int APS5_VABI sceVorbisDecTimeSeekLap(void* vf, double position) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_time_seek_lap(&handle.file, position)); });
}

int APS5_VABI sceVorbisDecTimeSeekPage(void* vf, double position) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_time_seek_page(&handle.file, position)); });
}

int APS5_VABI sceVorbisDecTimeSeekPageLap(void* vf, double position) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return RecordDecodeResult(handle, ov_time_seek_page_lap(&handle.file, position)); });
}

double APS5_VABI sceVorbisDecTimeTell(void* vf) {
    return WithHandle(vf, __func__, [](Handle& handle) { return ov_time_tell(&handle.file); });
}

double APS5_VABI sceVorbisDecTimeTotal(void* vf, int link) {
    return WithHandle(vf, __func__, [&](Handle& handle) { return ov_time_total(&handle.file, link); });
}

}
