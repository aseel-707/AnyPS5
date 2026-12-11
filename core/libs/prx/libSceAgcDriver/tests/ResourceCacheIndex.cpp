#include "prx/libSceAgcDriver/Graphics/include/ShaderResources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Texture.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace AgcDriver::Graphics;

namespace {

void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

ResourceCache::Key makeKey(std::uint32_t tag, std::uint32_t id) {
    return {tag, id, id ^ 0x9e3779b9u, tag + id};
}

void setBudgetEnv() {
#ifdef _WIN32
    _putenv_s("APS5_RESOURCE_CACHE_TABLE_ELEMENTS", "8192");
    _putenv_s("APS5_RESOURCE_CACHE_ENTRIES", "16384");
#else
    setenv("APS5_RESOURCE_CACHE_TABLE_ELEMENTS", "8192", 1);
    setenv("APS5_RESOURCE_CACHE_ENTRIES", "16384", 1);
#endif
}

void testTableElementsAndBindlessLru() {
    ResourceCache cache;
    cache.SetBase(16384, 8);
    check(ResourceCache::TableElementBudget() == 8192u, "unexpected table element budget");
    check(cache.TableElements() == 0u, "empty cache should have zero table elements");

    for (std::uint32_t i = 0; i < 200u; ++i) {
        cache.Insert(makeKey(1u, i), ShaderResources::CreateForTest(0u));
    }
    check(cache.Size() == 200u, "expected 200 non-bindless entries");
    check(cache.TableElements() == 0u, "non-bindless entries should contribute zero table elements");

    std::vector<std::shared_ptr<ShaderResources>> bindless;
    for (std::uint32_t i = 0; i < 4u; ++i) {
        auto res = ShaderResources::CreateForTest(2048u);
        bindless.push_back(res);
        cache.Insert(makeKey(2u, i), std::move(res));
    }
    check(cache.Size() == 204u, "expected 204 entries after bindless inserts");
    check(cache.TableElements() == 8192u, "expected 8192 total table elements");

    check(cache.Find(makeKey(2u, 0u)) == bindless[0], "Find should return bindless entry 0");
    check(cache.Touch(makeKey(2u, 1u)), "Touch should refresh bindless entry 1");

    std::vector<std::shared_ptr<ShaderResources>> evicted;
    auto fresh = ShaderResources::CreateForTest(4096u);
    cache.Insert(makeKey(2u, 4u), fresh, &evicted);
    check(cache.TableElements() == 8192u, "table elements should trim back to 8192");
    check(evicted.size() == 2u, "expected exactly 2 evicted bindless entries");
    check(evicted[0] == bindless[2] && evicted[1] == bindless[3], "bindless eviction must follow exact LRU order");
    check(cache.Find(makeKey(2u, 0u)) == bindless[0], "Find-refreshed bindless entry 0 must stay");
    check(cache.Find(makeKey(2u, 1u)) == bindless[1], "Touch-refreshed bindless entry 1 must stay");
    check(cache.Find(makeKey(2u, 4u)) == fresh, "newly inserted bindless entry must stay");
    check(cache.Size() == 203u, "non-bindless entries must not be evicted by table budget");

    evicted.clear();
    auto replaced = ShaderResources::CreateForTest(1024u);
    cache.Insert(makeKey(2u, 4u), replaced, &evicted);
    check(evicted.size() == 1u && evicted[0] == fresh, "key replacement must evict previous object");
    check(cache.TableElements() == 5120u, "table elements must reflect key replacement delta");

    cache.Remove(makeKey(2u, 4u), fresh.get());
    check(cache.TableElements() == 5120u, "Remove with mismatched object must be a no-op");
    cache.Remove(makeKey(2u, 4u), replaced.get());
    check(cache.TableElements() == 4096u, "Remove must subtract table elements");

    evicted.clear();
    auto huge = ShaderResources::CreateForTest(16384u);
    cache.Insert(makeKey(2u, 5u), huge, &evicted);
    check(evicted.size() == 2u, "oversized bindless insert should evict older bindless entries");
    check(cache.Find(makeKey(2u, 5u)) == huge, "oversized newly inserted bindless entry must not evict itself");
    check(cache.TableElements() == 16384u, "table elements must match remaining oversized entry");

    cache.Clear();
    check(cache.Size() == 0u && cache.TableElements() == 0u, "Clear must reset size and table elements");
}

void testStorageImageReverseIndexAndBatch() {
    ResourceCache cache;
    auto s0 = StorageTexture::CreateForTest(true);
    auto s1 = StorageTexture::CreateForTest(true);
    auto s2 = StorageTexture::CreateForTest(true);
    auto s3 = StorageTexture::CreateForTest(true);
    auto uncached = StorageTexture::CreateForTest(false);

    auto t0 = Texture::CreateForTest(s0);
    auto t1 = Texture::CreateForTest(s1);
    auto tPlain = Texture::CreateForTest(nullptr);

    cache.Insert(makeKey(10u, 9999u), ShaderResources::CreateForTest(128u, {}, {uncached}));
    check(cache.Size() == 0u && cache.TableElements() == 0u, "uncached storage image must be rejected on Insert");

    auto eStorageOnly = ShaderResources::CreateForTest(100u, {}, {s0});
    auto eSampledOnly = ShaderResources::CreateForTest(200u, {t0}, {});
    auto eBoth = ShaderResources::CreateForTest(300u, {t0, t0}, {s0, s0});
    auto eSharedBatch = ShaderResources::CreateForTest(400u, {t1}, {s2});
    auto eTryRemove = ShaderResources::CreateForTest(500u, {}, {s3});

    cache.Insert(makeKey(10u, 0u), eStorageOnly);
    cache.Insert(makeKey(10u, 1u), eSampledOnly);
    cache.Insert(makeKey(10u, 2u), eBoth);
    cache.Insert(makeKey(10u, 3u), eSharedBatch);
    cache.Insert(makeKey(10u, 4u), eTryRemove);
    for (std::uint32_t i = 0; i < 1000u; ++i) {
        cache.Insert(makeKey(11u, i), ShaderResources::CreateForTest(0u, {tPlain}, {}));
    }
    check(cache.Size() == 1005u && cache.TableElements() == 1500u, "unexpected initial cache state");

    std::vector<std::shared_ptr<ShaderResources>> evicted;
    cache.RemoveImage(s0.get(), &evicted);
    check(evicted.size() == 3u, "RemoveImage(s0) must evict all 3 referencing entries");
    check(cache.Size() == 1002u && cache.TableElements() == 900u, "RemoveImage(s0) must update size and table elements");
    check(cache.Find(makeKey(10u, 0u)) == nullptr && cache.Find(makeKey(10u, 1u)) == nullptr && cache.Find(makeKey(10u, 2u)) == nullptr, "evicted s0 entries must not be found");

    evicted.clear();
    check(cache.TryRemoveImage(s3.get(), &evicted), "TryRemoveImage should succeed when uncontended");
    check(evicted.size() == 1u && evicted[0] == eTryRemove, "TryRemoveImage must evict matching entry");
    check(cache.TableElements() == 400u, "TryRemoveImage must update table elements");

    evicted.clear();
    const std::array<const StorageTexture*, 2> batch{s1.get(), s2.get()};
    cache.RemoveImages(batch, &evicted);
    check(evicted.size() == 1u && evicted[0] == eSharedBatch, "batch RemoveImages must evict shared entry exactly once");
    check(cache.Size() == 1000u && cache.TableElements() == 0u, "unrelated entries must remain after batch RemoveImages");
}

void testReleasedTexturesQueueAndDrain() {
    ResourceCache cache;
    auto t0 = Texture::CreateForTest(nullptr);
    auto t1 = Texture::CreateForTest(nullptr);
    auto t2 = Texture::CreateForTest(nullptr);
    check(t0->Id() > 0u && t1->Id() > t0->Id() && t2->Id() > t1->Id(), "Texture::Id must be strictly monotonic and non-zero");

    auto e0 = ShaderResources::CreateForTest(10u, {t0}, {});
    auto e1 = ShaderResources::CreateForTest(20u, {t1}, {});
    auto eBoth = ShaderResources::CreateForTest(30u, {t0, t1}, {});
    auto eKeep = ShaderResources::CreateForTest(40u, {t2}, {});

    cache.Insert(makeKey(20u, 0u), e0);
    cache.Insert(makeKey(20u, 1u), e1);
    cache.Insert(makeKey(20u, 2u), eBoth);
    cache.Insert(makeKey(20u, 3u), eKeep);
    for (std::uint32_t i = 0; i < 1000u; ++i) {
        cache.Insert(makeKey(21u, i), ShaderResources::CreateForTest(0u, {t2}, {}));
    }

    t0->MarkReleased();
    ResourceCache::NoteReleasedTexture(t0->Id());
    t1->MarkReleased();
    ResourceCache::NoteReleasedTexture(t1->Id());

    std::vector<std::shared_ptr<ShaderResources>> evicted;
    auto eNew = ShaderResources::CreateForTest(50u, {t2}, {});
    cache.Insert(makeKey(20u, 4u), eNew, &evicted);
    check(evicted.size() == 3u, "dropReleasedTextures must evict all 3 entries referencing t0 or t1 without duplicates");
    check(cache.Size() == 1002u && cache.TableElements() == 90u, "table elements and size must match surviving entries");
    check(cache.Find(makeKey(20u, 3u)) == eKeep && cache.Find(makeKey(20u, 4u)) == eNew, "surviving and newly inserted entries must remain");

    cache.Insert(makeKey(20u, 5u), ShaderResources::CreateForTest(60u, {t0}, {}));
    check(cache.Find(makeKey(20u, 5u)) == nullptr && cache.TableElements() == 90u, "Insert must reject entries holding already-released textures");
}

void testRebindTexturesInPlace() {
    ResourceCache cache;
    auto sOld = StorageTexture::CreateForTest(true);
    auto sNew = StorageTexture::CreateForTest(true);
    auto sShared = StorageTexture::CreateForTest(true);

    auto tOld = Texture::CreateForTest(sOld);
    auto tNew = Texture::CreateForTest(sNew);
    auto tShared = Texture::CreateForTest(sShared);
    auto tPlain = Texture::CreateForTest(nullptr);

    auto eSingle = ShaderResources::CreateForTest(100u, {tOld}, {});
    cache.Insert(makeKey(30u, 0u), eSingle);
    eSingle->ReplaceTextureForTest(0u, tNew, &cache);

    std::vector<std::shared_ptr<ShaderResources>> evicted;
    cache.RemoveImage(sOld.get(), &evicted);
    check(evicted.empty() && cache.Find(makeKey(30u, 0u)) == eSingle, "old StorageSource must not evict rebound entry");

    tOld->MarkReleased();
    ResourceCache::NoteReleasedTexture(tOld->Id());
    cache.Insert(makeKey(30u, 1u), ShaderResources::CreateForTest(0u), &evicted);
    check(evicted.empty() && cache.Find(makeKey(30u, 0u)) == eSingle, "old Texture ID release must not evict rebound entry");

    cache.RemoveImage(sNew.get(), &evicted);
    check(evicted.size() == 1u && evicted[0] == eSingle, "new StorageSource must evict rebound entry");
    check(cache.TableElements() == 0u, "table elements must drop to 0 after rebound entry eviction");

    evicted.clear();
    auto eMultiStorage = ShaderResources::CreateForTest(150u, {tShared}, {sShared});
    cache.Insert(makeKey(30u, 2u), eMultiStorage);
    eMultiStorage->ReplaceTextureForTest(0u, tPlain, &cache);
    cache.RemoveImage(sShared.get(), &evicted);
    check(evicted.size() == 1u && evicted[0] == eMultiStorage, "remaining storageTextures reference must keep StorageSource indexed");

    evicted.clear();
    auto eMultiTex = ShaderResources::CreateForTest(175u, {tShared, tShared}, {});
    cache.Insert(makeKey(30u, 3u), eMultiTex);
    eMultiTex->ReplaceTextureForTest(0u, tPlain, &cache);
    tShared->MarkReleased();
    ResourceCache::NoteReleasedTexture(tShared->Id());
    cache.Insert(makeKey(30u, 4u), ShaderResources::CreateForTest(0u), &evicted);
    check(evicted.size() == 1u && evicted[0] == eMultiTex, "remaining duplicate Texture slot must keep texture ID indexed");

    evicted.clear();
    auto tA = Texture::CreateForTest(nullptr);
    auto tB = Texture::CreateForTest(nullptr);
    auto eRebindRelease = ShaderResources::CreateForTest(200u, {tA}, {});
    cache.Insert(makeKey(30u, 5u), eRebindRelease);
    eRebindRelease->ReplaceTextureForTest(0u, tB, &cache);
    tB->MarkReleased();
    ResourceCache::NoteReleasedTexture(tB->Id());
    cache.Insert(makeKey(30u, 6u), ShaderResources::CreateForTest(0u), &evicted);
    check(evicted.size() == 1u && evicted[0] == eRebindRelease, "new Texture ID release must evict rebound entry");
}

void testBulkRebindTextures() {
    ResourceCache cache;
    auto sKeepDirect = StorageTexture::CreateForTest(true);
    auto sDropAll = StorageTexture::CreateForTest(true);
    auto sDropOneOfTwo = StorageTexture::CreateForTest(true);
    auto sSwapA = StorageTexture::CreateForTest(true);
    auto sSwapB = StorageTexture::CreateForTest(true);
    auto sFresh = StorageTexture::CreateForTest(true);

    auto tKeepDirect = Texture::CreateForTest(sKeepDirect);
    auto tDropAll = Texture::CreateForTest(sDropAll);
    auto tDropOneOfTwo = Texture::CreateForTest(sDropOneOfTwo);
    auto tSwapA = Texture::CreateForTest(sSwapA);
    auto tSwapB = Texture::CreateForTest(sSwapB);
    auto tFresh = Texture::CreateForTest(sFresh);
    auto tPlain = Texture::CreateForTest(nullptr);

    std::vector<std::shared_ptr<Texture>> initialTextures = {
        tKeepDirect,
        tDropAll,
        tDropAll,
        tDropOneOfTwo,
        tDropOneOfTwo,
        tSwapA,
        tSwapB,
    };
    auto entry = ShaderResources::CreateForTest(256u, initialTextures, {sKeepDirect});
    cache.Insert(makeKey(35u, 0u), entry);

    const std::array<ResourceCache::TextureRebind, 6> rebinds{{
        {tSwapB->Id(), sSwapB.get(), tSwapA->Id(), sSwapA.get()},
        {tDropAll->Id(), sDropAll.get(), tPlain->Id(), nullptr},
        {tKeepDirect->Id(), sKeepDirect.get(), tFresh->Id(), sFresh.get()},
        {tDropOneOfTwo->Id(), sDropOneOfTwo.get(), tPlain->Id(), nullptr},
        {tDropAll->Id(), sDropAll.get(), tFresh->Id(), sFresh.get()},
        {tSwapA->Id(), sSwapA.get(), tSwapB->Id(), sSwapB.get()},
    }};
    cache.RebindTextures(entry.get(), rebinds);

    std::vector<std::shared_ptr<ShaderResources>> evicted;
    cache.RemoveImage(sDropAll.get(), &evicted);
    check(evicted.empty() && cache.Find(makeKey(35u, 0u)) == entry, "fully replaced StorageSource must not evict entry");

    tDropAll->MarkReleased();
    ResourceCache::NoteReleasedTexture(tDropAll->Id());
    cache.Insert(makeKey(35u, 1u), ShaderResources::CreateForTest(0u), &evicted);
    check(evicted.empty() && cache.Find(makeKey(35u, 0u)) == entry, "fully replaced Texture ID must not evict entry");

    tKeepDirect->MarkReleased();
    ResourceCache::NoteReleasedTexture(tKeepDirect->Id());
    cache.Insert(makeKey(35u, 2u), ShaderResources::CreateForTest(0u), &evicted);
    check(evicted.empty() && cache.Find(makeKey(35u, 0u)) == entry, "replaced tKeepDirect ID must not evict entry");

    cache.RemoveImage(sSwapA.get(), &evicted);
    check(evicted.size() == 1u && evicted[0] == entry, "net-zero swapped StorageSource must stay indexed");

    evicted.clear();
    auto tKeepDirect2 = Texture::CreateForTest(sKeepDirect);
    auto entryDirect = ShaderResources::CreateForTest(128u, {tKeepDirect2}, {sKeepDirect});
    cache.Insert(makeKey(35u, 3u), entryDirect);
    const std::array<ResourceCache::TextureRebind, 1> rebindDirect{{
        {tKeepDirect2->Id(), sKeepDirect.get(), tPlain->Id(), nullptr},
    }};
    cache.RebindTextures(entryDirect.get(), rebindDirect);
    cache.RemoveImage(sKeepDirect.get(), &evicted);
    check(evicted.size() == 1u && evicted[0] == entryDirect, "direct storageTextures reference must survive bulk rebind");

    evicted.clear();
    auto entryPartial = ShaderResources::CreateForTest(128u, {tDropOneOfTwo, tDropOneOfTwo}, {});
    cache.Insert(makeKey(35u, 4u), entryPartial);
    const std::array<ResourceCache::TextureRebind, 1> rebindPartial{{
        {tDropOneOfTwo->Id(), sDropOneOfTwo.get(), tFresh->Id(), sFresh.get()},
    }};
    cache.RebindTextures(entryPartial.get(), rebindPartial);
    cache.RemoveImage(sDropOneOfTwo.get(), &evicted);
    check(evicted.size() == 1u && evicted[0] == entryPartial, "remaining duplicate StorageSource must stay indexed after bulk rebind");

    evicted.clear();
    auto entryFresh = ShaderResources::CreateForTest(128u, {tPlain}, {});
    cache.Insert(makeKey(35u, 5u), entryFresh);
    const std::array<ResourceCache::TextureRebind, 1> rebindFresh{{
        {tPlain->Id(), nullptr, tFresh->Id(), sFresh.get()},
    }};
    cache.RebindTextures(entryFresh.get(), rebindFresh);
    cache.RemoveImage(sFresh.get(), &evicted);
    check(evicted.size() == 1u && evicted[0] == entryFresh, "newly added StorageSource in bulk rebind must evict entry");
}

void testReleaseQueueFullScanFallback() {
    static_assert(noexcept(ResourceCache::NoteReleasedTexture(0u)), "NoteReleasedTexture must be noexcept");
    ResourceCache cache;
    auto tVictim = Texture::CreateForTest(nullptr);
    auto tSurvivor = Texture::CreateForTest(nullptr);

    auto eVictim = ShaderResources::CreateForTest(64u, {tVictim}, {});
    auto eSurvivor = ShaderResources::CreateForTest(32u, {tSurvivor}, {});
    cache.Insert(makeKey(36u, 0u), eVictim);
    cache.Insert(makeKey(36u, 1u), eSurvivor);

    tVictim->MarkReleased();
    ResourceCache::NoteReleasedTexture(tVictim->Id());
    for (std::uint64_t i = 0; i < 65600u; ++i) {
        ResourceCache::NoteReleasedTexture(0x8000000000000000ull + i);
    }

    std::vector<std::shared_ptr<ShaderResources>> evicted;
    auto eNew = ShaderResources::CreateForTest(16u, {tSurvivor}, {});
    cache.Insert(makeKey(36u, 2u), eNew, &evicted);
    check(evicted.size() == 1u && evicted[0] == eVictim, "full-scan fallback must evict released texture entry");
    check(cache.Find(makeKey(36u, 1u)) == eSurvivor && cache.Find(makeKey(36u, 2u)) == eNew, "full-scan fallback must keep surviving entries");
    check(cache.TableElements() == 48u, "table elements must reflect full-scan eviction");
}

void testConcurrentReleaseAndAccess() {
    ResourceCache cache;
    std::atomic<bool> stop{false};
    std::vector<std::shared_ptr<StorageTexture>> images;
    for (int i = 0; i < 16; ++i) images.push_back(StorageTexture::CreateForTest(true));

    std::thread releaser([&] {
        for (int i = 0; i < 400; ++i) {
            auto tex = Texture::CreateForTest(images[static_cast<std::size_t>(i) % images.size()]);
            tex->MarkReleased();
            ResourceCache::NoteReleasedTexture(tex->Id());
        }
        stop.store(true, std::memory_order_release);
    });

    std::thread worker([&] {
        for (std::uint32_t i = 0; i < 400u; ++i) {
            auto tex = Texture::CreateForTest(images[i % images.size()]);
            auto res = ShaderResources::CreateForTest((i % 4u) == 0u ? 16u : 0u, {tex}, {images[i % images.size()]});
            const auto key = makeKey(40u, i % 64u);
            std::vector<std::shared_ptr<ShaderResources>> evicted;
            cache.Insert(key, std::move(res), &evicted);
            static_cast<void>(cache.Find(key));
            static_cast<void>(cache.Touch(key));
            static_cast<void>(cache.TableElements());
            if ((i % 16u) == 0u) {
                const std::array<const StorageTexture*, 2> batch{images[i % images.size()].get(), images[(i + 1u) % images.size()].get()};
                cache.RemoveImages(batch, &evicted);
            } else if ((i % 7u) == 0u) {
                static_cast<void>(cache.TryRemoveImage(images[i % images.size()].get(), &evicted));
            }
        }
    });

    releaser.join();
    worker.join();
    cache.Clear();
    check(cache.Size() == 0u && cache.TableElements() == 0u, "concurrent stress test must leave clean cache after Clear");
}

double measureIndexedOps(std::size_t backgroundEntries) {
    ResourceCache cache;
    auto bgStorage = StorageTexture::CreateForTest(true);
    auto bgTex = Texture::CreateForTest(nullptr);
    for (std::size_t i = 0; i < backgroundEntries; ++i) {
        cache.Insert(makeKey(50u, static_cast<std::uint32_t>(i)), ShaderResources::CreateForTest(0u, {bgTex}, {bgStorage}));
    }
    cache.Insert(makeKey(51u, 0u), ShaderResources::CreateForTest(4096u));
    cache.Insert(makeKey(51u, 1u), ShaderResources::CreateForTest(4096u));

    std::vector<std::shared_ptr<StorageTexture>> probeImages;
    for (int i = 0; i < 8; ++i) probeImages.push_back(StorageTexture::CreateForTest(true));
    std::array<const StorageTexture*, 8> probePtrs{};
    for (std::size_t i = 0; i < probeImages.size(); ++i) probePtrs[i] = probeImages[i].get();

    const auto start = std::chrono::steady_clock::now();
    std::uint64_t sink = 0;
    for (std::uint32_t iter = 0; iter < 500u; ++iter) {
        sink += cache.TableElements();
        auto probeTex = Texture::CreateForTest(probeImages[0]);
        auto res = ShaderResources::CreateForTest(4096u, {probeTex}, {probeImages[1]});
        std::vector<std::shared_ptr<ShaderResources>> evicted;
        cache.Insert(makeKey(52u, iter), std::move(res), &evicted);
        cache.RemoveImages(probePtrs, &evicted);
        probeTex->MarkReleased();
        ResourceCache::NoteReleasedTexture(probeTex->Id());
        cache.Insert(makeKey(53u, iter & 3u), ShaderResources::CreateForTest(0u), &evicted);
    }
    const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    check(sink > 0u, "table elements sink should be non-zero");
    return elapsed;
}

void testSublinearScaling() {
    const double smallMs = measureIndexedOps(512u);
    const double largeMs = measureIndexedOps(8192u);
    std::printf("ResourceCache scaling (500 rounds): 512 entries = %.3f ms, 8192 entries = %.3f ms\n", smallMs, largeMs);
    check(largeMs < std::max(smallMs * 8.0, 25.0), "indexed ResourceCache operations did not scale sub-linearly from 512 to 8192 entries");
}

}

int main() {
    setBudgetEnv();
    testTableElementsAndBindlessLru();
    testStorageImageReverseIndexAndBatch();
    testReleasedTexturesQueueAndDrain();
    testRebindTexturesInPlace();
    testBulkRebindTextures();
    testReleaseQueueFullScanFallback();
    testConcurrentReleaseAndAccess();
    testSublinearScaling();
    std::puts("resource cache index tests passed");
    return 0;
}
