/-
  Sort keys (ek/base/ek_sort.h) and the 2D renderer's keys (ek/render/ek_render.c, `ek_render_classes`).

  The renderer orders a frame's sprites by one u64 key each (group: target and layer; then depth) with a stable
  radix sort over only the bits where keys differ, [lo, hi) from `ek_sort_bits(OR, AND)`. That is right only if
  the OR and AND it is given bound every key. The renderer passed `(groups - 1) << depth_bits` as the groups'
  OR: for 3 groups (0, 1, 2) that is 2, bit 0 fell outside [lo, hi), and with every draw at one depth groups 0
  and 1 tied: a layer drawn after a higher one covered it (found writing these proofs; fixed with
  `ek_sort_count_or`, `test_sort_count_or` in tests/ek_tests.c).
-/
import Std.Tactic.BVDecide

namespace Ek.Sort

abbrev u32 := BitVec 32
abbrev u64 := BitVec 64

/-! ### `ek_sort_f32_key`: unsigned order of the result is the floats' order

```c
return bits & 0x80000000u ? ~bits : bits | 0x80000000u;
```
-/

def f32Key (b : u32) : u32 := if b &&& 0x80000000 != 0 then ~~~b else b ||| 0x80000000

/-- IEEE 754's totalOrder on bit patterns: negatives (sign set) before positives; among positives the larger
    magnitude is larger, among negatives smaller. So −NaN < −∞ < … < −0 < +0 < … < +∞ < +NaN. -/
def totalLt (a b : u32) : Bool :=
  let sa := a &&& 0x80000000 != 0
  let sb := b &&& 0x80000000 != 0
  let ma := a &&& 0x7FFFFFFF
  let mb := b &&& 0x7FFFFFFF
  if sa && !sb then true else if !sa && sb then false else if !sa then ma < mb else mb < ma

theorem f32Key_order (a b : u32) : (f32Key a < f32Key b) ↔ totalLt a b = true := by
  unfold f32Key totalLt; bv_decide

/-! ### `ek_sort_bits`: sorting the bits [lo, hi) orders the whole keys

```c
u64 differ = keys_or ^ keys_and;
*lo = differ ? EK_CTZ64(differ) : 0u;
*hi = differ ? 64u - EK_CLZ64(differ) : 0u;
```
ctz and clz are stated by what they mean: no bit of `differ` below lo, none at or above hi. -/

def field (k lo hi : u64) : u64 :=
  let w := hi - lo
  (k >>> lo) &&& (if w ≥ 64 then 0xFFFFFFFFFFFFFFFF#64 else (1#64 <<< w) - 1)

/-- Keys inside the bounds (no bit outside the OR, every bit of the AND) agree outside [lo, hi), so comparing
    their [lo, hi) fields compares them: a stable sort on the fields is a stable sort on the keys. -/
theorem field_orders (or_ and_ lo hi a b : u64) (hl : lo ≤ hi ∧ hi ≤ 64)
    (hlo : (or_ ^^^ and_) &&& ((1#64 <<< lo) - 1) = 0) (hhi : (or_ ^^^ and_) >>> hi = 0)
    (ha : a &&& ~~~or_ = 0 ∧ a &&& and_ = and_) (hb : b &&& ~~~or_ = 0 ∧ b &&& and_ = and_) :
    (a < b ↔ field a lo hi < field b lo hi) := by
  unfold field; bv_decide (config := { timeout := 300 })

/-! ### The renderer's bound on its keys

A key is `group_id << depth_bits | depth`, group ids dense in 0 .. groups-1, depth at most 2^depth_bits - 1. -/

/-- `ek_sort_count_or`: `~0 >> clz(count - 1)`; clz stated by its meaning (the top s bits of count - 1 clear). -/
def countOr (s : u64) : u64 := 0xFFFFFFFFFFFFFFFF#64 >>> s

/-- It bounds every number up to count - 1. -/
theorem countOr_bounds (c1 v s : u64) (hs : s ≤ 63) (hclz : c1 &&& ~~~(countOr s) = 0) (hv : v ≤ c1) :
    v &&& ~~~(countOr s) = 0 := by
  unfold countOr at *; bv_decide

/-- So every key of the frame is inside the OR the renderer passes (and the AND, depth_and, is 0 here). -/
theorem key_bounded (id depth c1 s db : u64) (hdb : db ≤ 32) (hs : s ≤ 63) (hclz : c1 &&& ~~~(countOr s) = 0)
    (hid : id ≤ c1) (hd : depth ≤ (1#64 <<< db) - 1) :
    ((id <<< db) ||| depth) &&& ~~~((countOr s <<< db) ||| ((1#64 <<< db) - 1)) = 0 := by
  unfold countOr at *; bv_decide

/-- The old bound, `(groups - 1) << depth_bits`, isn't one: with 3 groups and depth_bits 0, group 1's key has
    a bit the bound lacks. -/
theorem old_bound_misses : (1#64) &&& ~~~(3#64 - 1) ≠ 0 := by bv_decide

/-- …and it put groups 0 and 1 in one bucket: the sorted field [lo, hi) = [1, 2) of keys 0 and 1 is the same. -/
theorem old_bound_ties : field 0 1 2 = field 1 1 2 := by unfold field; bv_decide

end Ek.Sort
