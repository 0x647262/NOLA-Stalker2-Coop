#pragma once
// Ownership ledger for objects a layer pins by raising their GC root flag. The flag is a single
// bit shared by every layer, so a layer may only lower a flag it raised itself: an object that
// was already root-set when the layer looked (engine-owned, or pinned by another layer) is never
// recorded and is never unrooted by this layer.

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace s2n_root
{
template <class Ref> class Ledger
{
  public:
    // alreadyRooted is the flag state read before the layer touched it. Returns true when the
    // caller must now raise the flag; the object is then owned by this ledger until release().
    // makeRef runs only in that case.
    template <class MakeRef> bool acquire(bool alreadyRooted, MakeRef &&makeRef)
    {
        if (alreadyRooted)
            return false;
        owned_.push_back(std::forward<MakeRef>(makeRef)());
        return true;
    }
    // Calls lower(ref) once for every owned object and forgets them all.
    template <class Lower> void release(Lower &&lower)
    {
        for (const Ref &r : owned_)
            lower(r);
        owned_.clear();
    }
    // Roots taken under an earlier world epoch are released as soon as a later epoch is seen. A zero
    // epoch means no world is up and changes nothing. The epoch is recorded even while nothing is
    // owned, so an object acquired afterwards is never judged against a stale epoch.
    template <class Lower> void sync_epoch(uint64_t epoch, Lower &&lower)
    {
        if (!epoch)
            return;
        if (epoch_ && epoch != epoch_)
            release(std::forward<Lower>(lower));
        epoch_ = epoch;
    }
    size_t size() const
    {
        return owned_.size();
    }

  private:
    std::vector<Ref> owned_;
    uint64_t epoch_ = 0;
};
} // namespace s2n_root
