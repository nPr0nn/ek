/-
  Lanes (ek/base/ek_lane.c).

  1. `ek_lane_range` splits count items among the lanes: no gaps, no overlap, shares differing by one at
     most, every intermediate at most count (so the u64 arithmetic never wraps). Proofs.
  2. `ek_lane_sync` (the barrier) together with `ek_lane_assist` / `ek_lane_help` (lane 0 posts items, lanes
     waiting at the barrier run them): a model, one atomic operation per step, explored state by state for a few
     lane counts. Every interleaving ends with every lane past every barrier, every item run exactly once, and no
     assist returning before its items are done. This is sequential consistency: the C uses seq_cst for the
     handshake (task_active, task_users) and acquire/release elsewhere; weaker reorderings are TSan's
     (`./build -tsan`), not this model's. The exploration runs compiled (`native_decide`, which trusts Lean's
     compiler on top of its kernel): exhaustive over the model, not a proof about every lane count.
     Two mutations show it can fail: without the poster's wait for task_users to drain, or without the
     helper's second look at task_active (the "users before active" handshake), items run twice.
-/
import Std.Data.HashSet

namespace Ek.Lane

/-! ### `ek_lane_range`

```c
u64 share = count / lanes, extra = count % lanes;
u64 min = idx * share + EK_MIN(idx, extra);
return (ek_range_t){ .min = min, .max = min + share + (idx < extra ? 1 : 0) };
```
-/

def lo (count lanes i : Nat) : Nat := i * (count / lanes) + min i (count % lanes)
def size (count lanes i : Nat) : Nat := count / lanes + (if i < count % lanes then 1 else 0)

/-- Each lane's range ends where the next one's starts. -/
theorem range_next (count lanes i : Nat) : lo count lanes i + size count lanes i = lo count lanes (i + 1) := by
  unfold lo size; rw [Nat.succ_mul]; split <;> omega

theorem range_first (count lanes : Nat) : lo count lanes 0 = 0 := by simp [lo]

/-- The last lane's range ends at count. -/
theorem range_last (count lanes : Nat) (h : 0 < lanes) : lo count lanes lanes = count := by
  unfold lo; have := Nat.div_add_mod count lanes; have := Nat.mod_lt count h; omega

theorem range_mono (count lanes i k : Nat) : lo count lanes i ≤ lo count lanes (i + k) := by
  induction k with
  | zero => simp
  | succ k ih => have := range_next count lanes (i + k); rw [← Nat.add_assoc]; omega

/-- Every value the C computes for a lane is at most count: the u64 arithmetic is exact. -/
theorem range_bounded (count lanes i : Nat) (h : i < lanes) :
    i * (count / lanes) ≤ lo count lanes i ∧ lo count lanes i + size count lanes i ≤ count := by
  have hn := range_next count lanes i
  have hm := range_mono count lanes (i + 1) (lanes - (i + 1))
  have hl := range_last count lanes (by omega)
  rw [show i + 1 + (lanes - (i + 1)) = lanes by omega] at hm
  unfold lo at *; omega

/-- Shares differ by one at most. -/
theorem range_fair (count lanes i j : Nat) : size count lanes i ≤ size count lanes j + 1 := by
  unfold size; split <;> split <;> omega

/-! ### The barrier and the assist, as a transition system -/

structure Cfg where
  n : Nat                 -- lanes
  c : Nat                 -- items of the first assist (assist t has c + 2t: a stale claim, past one
                          -- count, can fall inside the next)
  t : Nat                 -- assists lane 0 posts before its first barrier
  s : Nat                 -- barriers every lane passes
  waitUsers : Bool := true -- mutation: false skips `while (task_users != 0)` in ek_lane_assist
  recheck : Bool := true   -- mutation: false skips ek_lane_help's second load of task_active
  deriving Repr

def Cfg.cap (k : Cfg) : Nat := k.c + 2 * k.t -- task_next saturates here: past every count, it only compares ≥

structure St where
  pc : Array Nat
  lgen : Array Nat        -- each lane's `gen` local
  li : Array Nat          -- each lane's claimed item
  gen : Nat
  arrived : Nat
  active : Bool
  users : Nat
  next : Nat
  done : Nat
  count : Nat
  task : Nat              -- which assist the fields (fn, ctx, count) describe
  runs : Array Nat        -- times each (assist, item) ran
  deriving BEq, Hashable, Repr

def St.init (k : Cfg) : St :=
  { pc := Array.replicate k.n 0, lgen := Array.replicate k.n 0, li := Array.replicate k.n 0, gen := 0,
    arrived := 0, active := false, users := 0, next := 0, done := 0, count := 0, task := 0,
    runs := Array.replicate (k.t * k.cap) 0 }

/-- Lane 0 runs 8 steps per assist first; then every lane runs the barrier, 10 steps each. -/
def syncStart (k : Cfg) (l : Nat) : Nat := if l == 0 then 8 * k.t else 0
def finalPc (k : Cfg) (l : Nat) : Nat := syncStart k l + 10 * k.s

/-- Claim: `i = task_next++` (saturating), then `i < task_count`. -/
def claim (k : Cfg) (st : St) (l yes no : Nat) : St :=
  let i := st.next
  let st := { st with next := min (st.next + 1) k.cap }
  if i < st.count then { st with li := st.li.set! l i, pc := st.pc.set! l yes } else { st with pc := st.pc.set! l no }

/-- Run the claimed item (task_fn reads the fields now), then `task_done++`. -/
def run (k : Cfg) (st : St) (l back : Nat) : St :=
  { st with runs := st.runs.modify (st.task * k.cap + st.li[l]!) (· + 1), done := st.done + 1,
            pc := st.pc.set! l back }

/-- One atomic step of lane l: none when it is blocked (waiting) or finished. -/
def step (k : Cfg) (st : St) (l : Nat) : Option St :=
  let pc := st.pc[l]!
  let go (s : St) (p : Nat) : Option St := some { s with pc := s.pc.set! l p }
  let sb := syncStart k l
  if pc < sb then -- ek_lane_assist, assist pc / 8
    let t := pc / 8
    let b := 8 * t
    match pc - b with
    | 0 => go { st with task := t, count := k.c + 2 * t } (b + 1)      -- task_fn, task_ctx, task_count
    | 1 => go { st with next := 0, done := 0 } (b + 2)             -- task_next = 0, task_done = 0
    | 2 => go { st with active := true } (b + 3)                   -- task_active = 1
    | 3 => some (claim k st l (b + 4) (b + 5))
    | 4 => some (run k st l (b + 3))
    | 5 => if st.done ≥ st.count then go st (b + 6) else none      -- while (task_done < count)
    | 6 => go { st with active := false } (b + 7)                  -- task_active = 0
    | _ => if !k.waitUsers || st.users == 0 then go st (b + 8) else none -- while (task_users != 0)
  else if pc ≥ finalPc k l then none
  else -- ek_lane_sync number (pc - sb) / 10
    let b := sb + 10 * ((pc - sb) / 10)
    match pc - b with
    | 0 => go { st with lgen := st.lgen.set! l st.gen } (b + 1)    -- gen = generation
    | 1 => let a := st.arrived                                     -- arrived++ == count - 1 ?
           go { st with arrived := a + 1 } (if a == k.n - 1 then b + 2 else b + 4)
    | 2 => go { st with arrived := 0 } (b + 3)
    | 3 => go { st with gen := st.lgen[l]! + 1 } (b + 10)          -- generation = gen + 1: through
    | 4 => if st.gen != st.lgen[l]! then go st (b + 10)            -- generation changed: through
           else if st.active then go st (b + 5) else none          -- ek_lane_help's first look, or wait
    | 5 => go { st with users := st.users + 1 } (if k.recheck then b + 6 else b + 7)
    | 6 => go st (if st.active then b + 7 else b + 8)               -- the second look
    | 7 => some (claim k st l (b + 9) (b + 8))
    | 8 => go { st with users := st.users - 1 } (b + 4)
    | _ => some (run k st l (b + 7))

def finished (k : Cfg) (st : St) : Bool :=
  (List.range k.n).all (fun l => st.pc[l]! == finalPc k l)

/-- What must hold in every state: no item ran twice, and an assist that returned left every item run. -/
def bad (k : Cfg) (st : St) : Option String :=
  if st.runs.any (· > 1) then some s!"an item ran twice: {repr st}" else
  let returned := min (st.pc[0]! / 8) k.t
  if (List.range returned).any (fun t => (List.range (k.c + 2 * t)).any (fun i => st.runs[t * k.cap + i]! != 1))
  then some s!"an assist returned with items not run: {repr st}" else none

/-- Depth-first over every interleaving. none: every state is good and every end is every lane through. -/
def explore (k : Cfg) : Option String × Nat := Id.run do
  let init := St.init k
  let mut seen : Std.HashSet St := ({} : Std.HashSet St).insert init
  let mut stack : Array St := #[init]
  let mut fuel := 50000000
  while fuel > 0 do
    fuel := fuel - 1
    match stack.back? with
    | none => return (none, seen.size)
    | some st =>
      stack := stack.pop
      if let some e := bad k st then return (some e, seen.size)
      let mut moved := false
      for l in List.range k.n do
        if let some s' := step k st l then
          moved := true
          if !seen.contains s' then
            seen := seen.insert s'
            stack := stack.push s'
      if !moved && !finished k st then return (some s!"stuck: {repr st}", seen.size)
      if !moved && (st.users != 0 || st.arrived != 0) then return (some s!"ended dirty: {repr st}", seen.size)
  return (some "out of fuel", seen.size)

/-- Two lanes, three, four: two assists then two barriers (the second sees the first's reset). 1 079,
    19 344 and 325 825 states. -/
theorem two_lanes   : (explore { n := 2, c := 2, t := 2, s := 2 }).1 = none := by native_decide
theorem three_lanes : (explore { n := 3, c := 2, t := 2, s := 2 }).1 = none := by native_decide
theorem four_lanes  : (explore { n := 4, c := 2, t := 2, s := 2 }).1 = none := by native_decide

/-- The model finds the faults the handshake prevents. -/
theorem without_wait_for_users : (explore { n := 2, c := 2, t := 2, s := 1, waitUsers := false }).1 ≠ none := by
  native_decide
theorem without_second_look : (explore { n := 2, c := 2, t := 2, s := 1, recheck := false }).1 ≠ none := by
  native_decide

end Ek.Lane
