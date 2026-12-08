#pragma once
// Released-body identity for L1. A released dead copy must not be adopted
// again, but the raw pointer is not a stable identity: the engine reuses an
// address for a new object, sometimes with the same host UID. Keep
// (host UID, local generation, weak name/class) and bound the tombstones.

#include <cstdint>
#include <iterator>
#include <string>
#include <unordered_map>
#include <utility>

namespace s2n_l1
{
    struct Tomb
    {
        int32_t uid = 0;
        uint32_t gen = 0;
        double released = 0;
        double seen = 0;
        std::string name;
        int cls = -1;
    };

    class RelMap
    {
      public:
        void release(uintptr_t ptr, int32_t uid, uint32_t gen, double now, const std::string& name, int cls)
        {
            if (!ptr) return;
            Tomb t;
            t.uid = uid;
            t.gen = gen;
            t.released = now;
            t.seen = now;
            t.name = name;
            t.cls = cls;
            m_[ptr] = std::move(t);
            if (m_.size() > 1024) prune(now, 60.0);
        }

        bool has(uintptr_t ptr) const { return m_.find(ptr) != m_.end(); }

        // True when this object is the released body and must stay out of the
        // live index. A live object at a reused address is a new body: drop the
        // tombstone and let it be indexed. A UID/generation mismatch is stale.
        bool skip(uintptr_t ptr, int32_t uid, uint32_t gen, double now, bool alive)
        {
            auto it = m_.find(ptr);
            if (it == m_.end()) return false;
            if (it->second.uid != uid || it->second.gen != gen || alive)
            {
                m_.erase(it);
                return false;
            }
            it->second.seen = now;
            return true;
        }

        void erase_identity(int32_t uid, uint32_t gen, const std::string& name)
        {
            for (auto it = m_.begin(); it != m_.end();)
                it = (it->second.uid == uid && it->second.gen == gen && (name.empty() || it->second.name == name)) ? m_.erase(it) : std::next(it);
        }

        void prune(double now, double window)
        {
            for (auto it = m_.begin(); it != m_.end();)
                it = now - it->second.seen > window ? m_.erase(it) : std::next(it);
        }

        size_t size() const { return m_.size(); }
        void clear() { m_.clear(); }

      private:
        std::unordered_map<uintptr_t, Tomb> m_;
    };
}
