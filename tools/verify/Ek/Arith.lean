/-
  Integer arithmetic the engine relies on, mirrored from the C one statement at a time as
  `BitVec` (C's unsigned arithmetic: wrapping at 2^32 or 2^64) and proved for every input with `bv_decide` (a SAT
  solver over the bits, its answer checked by Lean's kernel). A change to one of the C functions changes its model
  here; `tools/verify/run.sh` checks them all.
-/
import Std.Tactic.BVDecide

namespace Ek.Arith

/-! ### `ek_mul_ok` (ek/base/ek_base.h): count * size without overflow

```c
static inline bool ek_mul_ok(u64 a, u64 b, u64 *out) {
  if (a != 0 && b > UINT64_MAX / a) return false;
  *out = a * b;
  return true;
}
```
-/

def mulOk (a b : BitVec 64) : Option (BitVec 64) :=
  if a != 0 && b > BitVec.allOnes 64 / a then none else some (a * b)

/-- It refuses exactly the products that don't fit in 64 bits, and the product it gives is the true one. -/
theorem mulOk_spec (a b : BitVec 64) :
    (mulOk a b).isSome = (a.toNat * b.toNat < 2 ^ 64) ∧
    ∀ p, mulOk a b = some p → p.toNat = a.toNat * b.toNat := by
  unfold mulOk
  by_cases ha : a = 0
  · subst ha; simp
  · have hpos : 0 < a.toNat := by
      rcases Nat.eq_zero_or_pos a.toNat with h | h
      · exact absurd (BitVec.eq_of_toNat_eq (by simpa using h)) ha
      · exact h
    have hdiv : (BitVec.allOnes 64 / a).toNat = (2 ^ 64 - 1) / a.toNat := by
      rw [BitVec.toNat_udiv, BitVec.toNat_allOnes]
    have key : b.toNat ≤ (2 ^ 64 - 1) / a.toNat ↔ a.toNat * b.toNat < 2 ^ 64 := by
      rw [Nat.le_div_iff_mul_le hpos, Nat.mul_comm b.toNat a.toNat]; omega
    have hlt : (BitVec.allOnes 64 / a < b) ↔ ¬ (a.toNat * b.toNat < 2 ^ 64) := by
      rw [BitVec.lt_def, hdiv, ← key]; omega
    generalize hM : BitVec.allOnes 64 / a = M at hlt ⊢
    have hne : (a != 0) = true := by simpa using ha
    rw [hne, Bool.true_and]
    by_cases hb : M < b
    · have hn := hlt.mp hb
      have hd : decide (b > M) = true := by simpa using hb
      simp only [hd, ↓reduceIte, Option.isSome_none, hn, reduceCtorEq,
        false_implies, implies_true, and_self]
    · have hfit : a.toNat * b.toNat < 2 ^ 64 :=
        Classical.byContradiction fun h => hb (hlt.mpr h)
      have hd : decide (b > M) = false := by simpa using hb
      simp only [hd, Bool.false_eq_true, ↓reduceIte, Option.isSome_some, hfit, Option.some.injEq,
        true_and]
      intro p hp; subst hp
      rw [BitVec.toNat_mul, Nat.mod_eq_of_lt hfit]

/-! ### `ek_align_up_ok` (ek/base/ek_arena.c)

```c
static bool ek_align_up_ok(u64 x, u64 align, u64 *out) {
  if (x > UINT64_MAX - (align - 1u)) return false;
  *out = (x + align - 1u) & ~(align - 1u);
  return true;
}
```
Callers assert `align` is a power of two. -/

def alignUpOk (x align : BitVec 64) : Option (BitVec 64) :=
  if x > BitVec.allOnes 64 - (align - 1) then none else some ((x + align - 1) &&& ~~~(align - 1))

/-- For any power-of-two alignment: it fails only when the rounded value can't be held, and otherwise gives the
    least multiple of align at or above x. -/
theorem alignUpOk_some (x align r : BitVec 64) (hp : align ≠ 0 ∧ align &&& (align - 1) = 0)
    (hr : alignUpOk x align = some r) : r ≥ x ∧ r - x < align ∧ r &&& (align - 1) = 0 := by
  unfold alignUpOk at hr
  split at hr
  · cases hr
  · cases hr; rename_i hx; bv_decide

theorem alignUpOk_none (x align : BitVec 64) (hp : align ≠ 0 ∧ align &&& (align - 1) = 0)
    (hr : alignUpOk x align = none) : ∀ m : BitVec 65, m ≥ x.zeroExtend 65 → m &&& (align.zeroExtend 65 - 1) = 0 →
      m ≥ 0x10000000000000000#65 := by
  unfold alignUpOk at hr
  split at hr
  · rename_i hx; intro m hm ha; bv_decide
  · cases hr

/-! ### The arena's chained-block size (ek/base/ek_arena.c, `ek_arena_push_impl`)

```c
u64 need = ek_align_up(EK_ARENA_HEADER, align) + size;
if (need < size) EK_FATAL(...);   // wrapped around
```
-/

/-- An unsigned sum wraps exactly when it comes out smaller than an addend. -/
theorem add_wraps_iff (h s : BitVec 64) : (h + s < s) ↔ (h.toNat + s.toNat ≥ 2 ^ 64) := by
  rw [BitVec.lt_def, BitVec.toNat_add]
  have := h.isLt; have := s.isLt
  omega

end Ek.Arith
