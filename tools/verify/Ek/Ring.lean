/-
  Single-producer single-consumer rings with free-running u32 counters: the microphone's
  (ek/api/ek_audio_api.c, `ek_mic_callback` writes, `ek_mic_read` reads) and the pushed audio streams'
  (`ek_stream_write`). The counters only grow (wrapping at 2^32); the slot of counter i is i & (CAP - 1). Each
  side's step is mirrored as `BitVec 32` and proved, for every pair of counters, to keep the ring's invariant (at
  most CAP frames unread) and to copy only inside the ring, never over frames the other side hasn't finished with.
  CAP is any power of two up to 2^31 (the microphone's is 2^18).
-/
import Std.Tactic.BVDecide

namespace Ek.Ring

abbrev u32 := BitVec 32
def min32 (a b : u32) : u32 := if a < b then a else b

/-- A power of two, 1 .. 2^31. -/
def Pow2 (cap : u32) : Prop := cap ≠ 0 ∧ cap &&& (cap - 1) = 0

/-! ### The writer (`ek_mic_callback`)

```c
u32 n = EK_MIN(count, EK_MIC_RING - (w - r));
u32 at = w & (EK_MIC_RING - 1u), first = EK_MIN(n, EK_MIC_RING - at);
EK_MEM_COPY(m->ring + at * ch, frames, first * ch * sizeof(f32));          // [at, at + first)
EK_MEM_COPY(m->ring, frames + first * ch, (n - first) * ch * sizeof(f32));  // [0, n - first)
sp_atomic_u32_store(&m->write, w + n, SP_ATOMIC_RELEASE);
```
-/

/-- The writer keeps at most CAP unread, writes n ≤ count frames, its two copies stay inside the ring, and the
    slots it writes are free: unread frames sit in the slots of r .. w-1, and the new ones in w .. w+n-1, which
    don't meet them (n ≤ CAP - used). -/
theorem write_step (cap w r count : u32) (hp : Pow2 cap) (hinv : w - r ≤ cap) :
    let n := min32 count (cap - (w - r))
    let at_ := w &&& (cap - 1)
    let first := min32 n (cap - at_)
    (w + n) - r ≤ cap ∧ n ≤ count ∧
    at_ + first ≤ cap ∧ first ≤ n ∧ n - first ≤ at_ ∧
    (w - r) + n ≤ cap := by
  unfold min32 Pow2 at *; bv_decide

/-! ### The reader (`ek_mic_read`)

```c
u32 n = EK_MIN(w - r, max), ch = m->channels;
u32 at = r & (EK_MIC_RING - 1u), first = EK_MIN(n, EK_MIC_RING - at);
EK_MEM_COPY(frames, m->ring + at * ch, first * ch * sizeof(f32));           // [at, at + first)
EK_MEM_COPY(frames + first * ch, m->ring, (n - first) * ch * sizeof(f32));  // [0, n - first)
sp_atomic_u32_store(&m->read, r + n, SP_ATOMIC_RELEASE);
```
-/

/-- The reader takes only written frames, its copies stay inside the ring, and the invariant holds after. -/
theorem read_step (cap w r max : u32) (hp : Pow2 cap) (hinv : w - r ≤ cap) :
    let n := min32 (w - r) max
    let at_ := r &&& (cap - 1)
    let first := min32 n (cap - at_)
    w - (r + n) ≤ cap ∧ n ≤ w - r ∧ n ≤ max ∧
    at_ + first ≤ cap ∧ first ≤ n ∧ n - first ≤ at_ := by
  unfold min32 Pow2 at *; bv_decide

/-! ### `ek_stream_space` and `ek_stream_write`

```c
u32 used = write - read;
return s->capacity - EK_MIN(used, s->capacity);
...
u32 n = EK_MIN(count, ek_stream_space(e, stream));
for (u32 i = 0; i < n; i++) dst = data + ((write + i) & (capacity - 1u)) * channels; ...
```
-/

/-- Every frame written lands in a free slot: slot (w + i) is none of the unread r .. w-1. Proved on slot
    numbers: (w + i) - r ≥ used for each i < n, and below CAP, so it is a slot no unread frame holds. -/
theorem stream_write_free (cap w r count i : u32) (hp : Pow2 cap) (hinv : w - r ≤ cap) :
    let space := cap - min32 (w - r) cap
    let n := min32 count space
    i < n → (w - r) ≤ (w + i) - r ∧ (w + i) - r < cap := by
  unfold min32 Pow2 at *; bv_decide

end Ek.Ring
