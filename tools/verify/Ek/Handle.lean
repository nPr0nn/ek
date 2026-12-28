/-
  Generational handles (ek/base/ek_handle.h, ek_handle.c): a u32 with the slot index in the low 20 bits and the
  slot's generation in the high 12. Generations start at 1 and step on each free, 4095 wrapping to 1, so 0 is never
  a live handle. Proved here: packing round-trips and never makes 0; and the exact guarantee a free gives (a stale
  handle stays dead through 4094 later frees of its slot, and comes back on the 4095th: the generation's period).
-/
import Std.Tactic.BVDecide

namespace Ek.Handle

abbrev u32 := BitVec 32
def indexBits : Nat := 20
def indexMask : u32 := 0xFFFFF
def genMax : u32 := 0xFFF

/-- `(pool->generations[index] << EK_HANDLE_INDEX_BITS) | index` -/
def pack (gen index : u32) : u32 := (gen <<< 20) ||| index
/-- `ek_handle_index` -/
def index (h : u32) : u32 := h &&& indexMask
def gen (h : u32) : u32 := h >>> 20

theorem pack_roundtrip (g i : u32) (hg : 1 ≤ g ∧ g ≤ genMax) (hi : i ≤ indexMask) :
    index (pack g i) = i ∧ gen (pack g i) = g ∧ pack g i ≠ 0 := by
  unfold index gen pack indexMask genMax at *; bv_decide

/-- `ek_pool_free`: `gen == EK_HANDLE_GEN_MAX ? 1 : gen + 1` -/
def nextGen (g : Nat) : Nat := if g = 4095 then 1 else g + 1

/-- The generation a slot has after k frees. -/
def genAfter (g : Nat) : Nat → Nat
  | 0 => g
  | k + 1 => nextGen (genAfter g k)

theorem nextGen_range (g : Nat) (h : 1 ≤ g ∧ g ≤ 4095) : 1 ≤ nextGen g ∧ nextGen g ≤ 4095 := by
  unfold nextGen; split <;> omega

/-- In closed form: generations walk 1 .. 4095 round a circle. -/
theorem genAfter_eq (g k : Nat) (h : 1 ≤ g ∧ g ≤ 4095) : genAfter g k = (g - 1 + k) % 4095 + 1 := by
  induction k with
  | zero => simp [genAfter]; omega
  | succ k ih => simp only [genAfter, ih, nextGen]; split <;> omega

/-- What a free promises: the freed handle (generation g) is dead through the next 4094 frees of its slot, and alive
    again (the ABA case) exactly when the slot has been freed a multiple of 4095 times since. -/
theorem stale_until_wrap (g k : Nat) (h : 1 ≤ g ∧ g ≤ 4095) :
    genAfter g k = g ↔ k % 4095 = 0 := by
  rw [genAfter_eq g k h]; omega

end Ek.Handle
