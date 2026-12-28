/-
  The physics broadphase's pair set (ek/physics/ek_physics_common.h): an open-addressed table with linear
  probing, deletion by backward shift (no tombstones), keys from `ek_phys_pair_key_2d`.

  1. The pair key: symmetric, never 0 (0 marks an empty slot), and two pairs share a key only if they are the
     same pair. Proofs, for shape indices below 2^32 - 1.
  2. add / remove / contains, the C loop for loop with the hash left as any function: for small tables, every
     hash assignment and every sequence of adds and removes, the table answers `contains` as a plain set would,
     counts it, and `add` says whether the key was there. A full table refuses (add answers "present"): checked
     too. Explored compiled (`native_decide`, as in Lane.lean).
-/
import Std.Tactic.BVDecide
import Std.Data.HashSet

namespace Ek.PairSet

/-! ### `ek_phys_pair_key_2d` -/

def pairKey (a b : BitVec 32) : BitVec 64 :=
  let k1 := a.zeroExtend 64 + 1
  let k2 := b.zeroExtend 64 + 1
  if k1 < k2 then (k1 <<< 32) ||| k2 else (k2 <<< 32) ||| k1

theorem pairKey_symm (a b : BitVec 32) : pairKey a b = pairKey b a := by unfold pairKey; bv_decide

theorem pairKey_ne_zero (a b : BitVec 32) : pairKey a b ≠ 0 := by unfold pairKey; bv_decide

theorem pairKey_inj (a b c d : BitVec 32) (ha : a ≠ 0xFFFFFFFF) (hb : b ≠ 0xFFFFFFFF) (hc : c ≠ 0xFFFFFFFF)
    (hd : d ≠ 0xFFFFFFFF) (h : pairKey a b = pairKey c d) : (a = c ∧ b = d) ∨ (a = d ∧ b = c) := by
  unfold pairKey at h; bv_decide

/-! ### The table -/

structure Tbl where
  keys : Array Nat       -- 0 is empty
  count : Nat
  deriving BEq, Hashable, Repr

/-- `hash` gives each key (1 ..) its natural slot (`hash64(key) & mask`); cap is a power of two. -/
structure Cfg where
  cap : Nat
  hash : Array Nat       -- hash[key - 1]

def nat (k : Cfg) (key : Nat) : Nat := k.hash[key - 1]! % k.cap
def nxt (k : Cfg) (i : Nat) : Nat := (i + 1) % k.cap

/-- `while (keys[index] != 0) { if (keys[index] == key) return true; index = next; }` (fuel: cap steps;
    the C relies on an empty slot existing, which add's full check keeps). -/
def probe (k : Cfg) (t : Tbl) (key : Nat) : Nat × Bool := Id.run do
  let mut i := nat k key
  for _ in [0:k.cap] do
    if t.keys[i]! == 0 then return (i, false)
    if t.keys[i]! == key then return (i, true)
    i := nxt k i
  return (i, false) -- no empty slot: never reached (checked below)

def contains (k : Cfg) (t : Tbl) (key : Nat) : Bool := (probe k t key).2

def add (k : Cfg) (t : Tbl) (key : Nat) : Tbl × Bool :=
  let (i, found) := probe k t key
  if found then (t, true)
  else if t.count + 1 ≥ k.cap then (t, true)
  else ({ keys := t.keys.set! i key, count := t.count + 1 }, false)

def remove (k : Cfg) (t : Tbl) (key : Nat) : Tbl × Bool := Id.run do
  let (index, found) := probe k t key
  if !found then return (t, false)
  let mut keys := t.keys
  let mut hole := index
  let mut scan := nxt k hole
  for _ in [0:k.cap] do
    if keys[scan]! == 0 then break
    let natural := nat k keys[scan]!
    let distScan := (scan + k.cap - natural) % k.cap
    let distHole := (hole + k.cap - natural) % k.cap
    if distHole < distScan then
      keys := keys.set! hole keys[scan]!
      hole := scan
    scan := nxt k scan
  return ({ keys := keys.set! hole 0, count := t.count - 1 }, true)

/-- Every reachable table, from every sequence of adds and removes of keys 1 .. n, agrees with the set it
    stands for. none: it always does. -/
def explore (k : Cfg) (n : Nat) : Option String := Id.run do
  let init : Tbl × List Nat := ({ keys := Array.replicate k.cap 0, count := 0 }, [])
  let mut seen : Std.HashSet Tbl := ({} : Std.HashSet Tbl).insert init.1
  let mut stack : Array (Tbl × List Nat) := #[init]
  let mut fuel := 10000000
  while fuel > 0 do
    fuel := fuel - 1
    match stack.back? with
    | none => return none
    | some (t, set) =>
      stack := stack.pop
      if (t.keys.toList.filter (· != 0)).length != t.count || t.count != set.length then
        return some s!"count wrong: {repr t}"
      if !(t.keys.any (· == 0)) then return some s!"no empty slot: {repr t}"
      for key in List.range' 1 n do
        if contains k t key != set.contains key then return some s!"contains {key} wrong: {repr t}"
        let (t1, was) := add k t key
        let full := t.count + 1 ≥ k.cap
        if was != (set.contains key || full) then return some s!"add {key} answered wrong: {repr t}"
        let set1 := if was then set else key :: set
        let (t2, had) := remove k t key
        if had != set.contains key then return some s!"remove {key} answered wrong: {repr t}"
        let set2 := set.filter (· != key)
        for (t', s') in [(t1, set1), (t2, set2)] do
          if !seen.contains t' then
            seen := seen.insert t'
            stack := stack.push (t', s')
  return some "out of fuel"

/-- Every hash assignment of n keys into cap slots. -/
def allHashes (cap n : Nat) : List (Array Nat) :=
  (List.range (cap ^ n)).map fun code => (List.range n).toArray.map fun j => code / cap ^ j % cap

def checkAll (cap n : Nat) : Bool :=
  (allHashes cap n).all fun h => explore { cap := cap, hash := h } n == none

/-- 8 slots, 4 keys (4 096 hash assignments, chains that wrap past the end); 4 slots, 4 keys, where the table fills (256). -/
theorem pairSet_8_4 : checkAll 8 4 = true := by native_decide
theorem pairSet_4_4 : checkAll 4 4 = true := by native_decide

/-- The check sees faults: deletion that just empties the slot, no shift, loses keys that probed past it. -/
def removeNoShift (k : Cfg) (t : Tbl) (key : Nat) : Tbl × Bool :=
  let (i, found) := probe k t key
  if found then ({ keys := t.keys.set! i 0, count := t.count - 1 }, true) else (t, false)

theorem no_shift_loses_keys :
    let k : Cfg := { cap := 4, hash := #[0, 0] }
    let t := (add k (add k { keys := #[0, 0, 0, 0], count := 0 } 1).1 2).1
    contains k (removeNoShift k t 1).1 2 = false := by native_decide

end Ek.PairSet
