/-
  The GPU layer's integer checks (ek/gpu/vulkan/ek_gpu_vulkan.c, ek/gpu/webgpu/ek_gpu_webgpu.c).

  `ek_gpu_transient_alloc` hands out the frame's transient memory (EK_GPU_TRANSIENT_BYTES = 64 MiB) by an atomic
  add of the size rounded up to 256. It used to round first and check `offset + aligned > BYTES`: for a size near
  2^64 both wrap, the check passes, and the caller gets a pointer with a size far past the buffer (and the counter
  wrapped for every later allocation). Now a size past BYTES fails first and the check is `offset > BYTES -
  aligned`. Uploads (`ek_gpu_texture_upload`, `ek_gpu_buffer_upload`) check ranges in the subtracting form too.
-/
import Std.Tactic.BVDecide

namespace Ek.Gpu

abbrev u64 := BitVec 64

def BYTES : u64 := 0x4000000   -- EK_MB(64)
def ALIGN : u64 := 256

/-- The C after the fix: the aligned size, and whether the allocation at `offset` (the counter's old value)
    is handed out. -/
def aligned (size : u64) : u64 := if size ≤ BYTES then (size + ALIGN - 1) &&& ~~~(ALIGN - 1) else 0
def grants (offset size : u64) : Bool := aligned size != 0 && !(offset > BYTES - aligned size)

/-- What is handed out lies inside the frame's memory, holds size bytes, and starts on 256 when the counter
    did (it only ever adds multiples of 256). -/
theorem alloc_inside (offset size : u64) (h : grants offset size = true) :
    offset.zeroExtend 65 + (aligned size).zeroExtend 65 ≤ BYTES.zeroExtend 65 ∧ -- the sum, without wrapping
    size ≤ aligned size ∧ (aligned size) % ALIGN = 0 := by
  unfold grants aligned BYTES ALIGN at *; bv_decide

theorem alloc_aligned (offset size : u64) (h : offset % ALIGN = 0) (hg : grants offset size = true) :
    offset % ALIGN = 0 ∧ (offset + aligned size) % ALIGN = 0 := by
  unfold grants aligned BYTES ALIGN at *; bv_decide

/-- The old check: `aligned = (size + 255) & ~255; offset + aligned > BYTES` fails. -/
def oldAligned (size : u64) : u64 := (size + ALIGN - 1) &&& ~~~(ALIGN - 1)
def oldGrants (offset size : u64) : Bool := oldAligned size != 0 && !(offset + oldAligned size > BYTES)

/-- It handed out 2^64 - 256 bytes at offset 256. -/
theorem old_alloc_wraps : oldGrants 256 0xFFFFFFFFFFFFFF00 = true := by decide

/-! ### Upload ranges: `x > W || w > W - x` rejects exactly the ranges past W, without computing x + w -/

theorem range_check (x w W : u64) :
    (x > W ∨ w > W - x) ↔ x.zeroExtend 65 + w.zeroExtend 65 > W.zeroExtend 65 := by
  bv_decide

end Ek.Gpu
