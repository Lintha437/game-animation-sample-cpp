#include "Utilities/SamplePropertyAccess.h"

#include "HAL/CriticalSection.h"
#include "Misc/ScopeRWLock.h"
#include "UObject/CoreRedirects.h"
#include "UObject/UObjectGlobals.h"

#include <atomic>

namespace SamplePropertyAccess
{
    namespace
    {
        struct FPropertyCacheKey
        {
            const UStruct* Type = nullptr;
            FName Name;

            bool operator==(const FPropertyCacheKey& Other) const
            {
                return Type == Other.Type && Name == Other.Name;
            }
        };

        FORCEINLINE uint32 GetTypeHash(const FPropertyCacheKey& Key)
        {
            return HashCombineFast(::GetTypeHash(Key.Type), GetTypeHash(Key.Name));
        }

        struct FL1CacheSlot
        {
            uint64 Generation = 0;
            const UStruct* Type = nullptr;
            FName Name;
            const FProperty* Property = nullptr;
        };

        constexpr uint32 L1SlotCount = 128;
        FRWLock GPropertyCacheLock;
        TMap<FPropertyCacheKey, const FProperty*> GPropertyCache;
        std::atomic<uint64> GCacheGeneration{1};
        std::atomic<bool> GDelegatesRegistered{false};

        void ResetPropertyCache()
        {
            FWriteScopeLock WriteLock(GPropertyCacheLock);
            GPropertyCache.Reset();
            GCacheGeneration.fetch_add(1, std::memory_order_release);
        }

        void EnsureCacheInvalidationHooks()
        {
            if (!GDelegatesRegistered.load(std::memory_order_acquire))
            {
                FWriteScopeLock WriteLock(GPropertyCacheLock);
                if (!GDelegatesRegistered.load(std::memory_order_relaxed))
                {
                    FCoreUObjectDelegates::GetPostGarbageCollect().AddStatic(&ResetPropertyCache);
                    FCoreUObjectDelegates::ReloadCompleteDelegate.AddLambda([](EReloadCompleteReason)
                    {
                        ResetPropertyCache();
                    });
                    GDelegatesRegistered.store(true, std::memory_order_release);
                }
            }
        }
    }

    const FProperty* FindCachedProperty(const UStruct* Type, FName Name)
    {
        if (!Type || Name.IsNone())
        {
            return nullptr;
        }

        const uint64 Gen = GCacheGeneration.load(std::memory_order_acquire);
        thread_local FL1CacheSlot LocalSlots[L1SlotCount];
        const uint32 Hash = HashCombineFast(::GetTypeHash(Type), GetTypeHash(Name));
        FL1CacheSlot& Slot = LocalSlots[Hash & (L1SlotCount - 1)];
        if (Slot.Generation == Gen && Slot.Type == Type && Slot.Name == Name)
        {
            return Slot.Property;
        }

        EnsureCacheInvalidationHooks();

        const FPropertyCacheKey Key{Type, Name};
        const FProperty* Found = nullptr;
        bool bHitL2 = false;
        {
            FReadScopeLock ReadLock(GPropertyCacheLock);
            if (const FProperty* const* Cached = GPropertyCache.Find(Key))
            {
                Found = *Cached;
                bHitL2 = true;
            }
        }

        if (!bHitL2)
        {
            Found = Type->FindPropertyByName(Name);
            FWriteScopeLock WriteLock(GPropertyCacheLock);
            // Re-check generation in case GC cleared the cache while resolving.
            if (GCacheGeneration.load(std::memory_order_relaxed) == Gen)
            {
                GPropertyCache.Add(Key, Found);
            }
        }

        const uint64 StoreGen = GCacheGeneration.load(std::memory_order_acquire);
        if (StoreGen == Gen)
        {
            Slot.Generation = StoreGen;
            Slot.Type = Type;
            Slot.Name = Name;
            Slot.Property = Found;
        }
        return Found;
    }
}
