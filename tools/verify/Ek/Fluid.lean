/-
  Sample 33's water (samples/33_fluids): why it can't blow up, whatever the panel's settings. Over the rationals: exact
  arithmetic, so rounding is the stability check's to find (33_fluids --check), not these proofs'.

  - The pressure solve (fluid_grid.bento): every relaxation, coarse or fine, lowers one energy; what the solve leaves,
    converged or not, adds no motion but what pushes overfull cells apart, and no pressure grows without bound.
  - Moving the water (grid_move): no cell gives more than it has, and what one gives the others get. No water gets out
    of the tiles the passes run over.
  - The particles (fluid_sph.bento): the explicit step loses energy as long as it is short enough.
-/
namespace Ek.Fluid

/-! ### Sums over the grid's cells and faces -/

def sum : Nat → (Nat → Rat) → Rat
  | 0, _ => 0
  | n + 1, f => sum n f + f n

theorem sum_congr {f g : Nat → Rat} (n : Nat) (h : ∀ i, f i = g i) : sum n f = sum n g := by
  have : f = g := funext h
  rw [this]

theorem sum_add (n : Nat) (f g : Nat → Rat) : sum n (fun i => f i + g i) = sum n f + sum n g := by
  induction n with
  | zero => simp only [sum]; grind
  | succ n ih => simp only [sum, ih]; grind

theorem sum_mul (n : Nat) (t : Rat) (f : Nat → Rat) : sum n (fun i => t * f i) = t * sum n f := by
  induction n with
  | zero => simp [sum]
  | succ n ih => simp only [sum, ih]; grind

theorem sum_nonneg (n : Nat) (f : Nat → Rat) (h : ∀ i, 0 ≤ f i) : 0 ≤ sum n f := by
  induction n with
  | zero => simp [sum]
  | succ n ih => have := h n; simp only [sum]; grind

theorem sum_le (n : Nat) (f g : Nat → Rat) (h : ∀ i, f i ≤ g i) : sum n f ≤ sum n g := by
  induction n with
  | zero => simp [sum]
  | succ n ih => have := h n; simp only [sum]; grind

theorem sq_nonneg (x : Rat) : 0 ≤ x * x := by
  rcases Rat.le_total (a := 0) (b := x) with h | h
  · exact Rat.mul_nonneg h h
  · have := Rat.mul_nonneg (a := -x) (b := -x) (by grind) (by grind); grind

/-! ### The pressure solve

  A grid: nf open faces, the cells on their two sides (a above or left, c below or right), and which of those hold water
  (1) or air (0: its pressure is 0). u is the faces' velocity once the hydrostatic push is off it, s what pushes
  overfull cells apart, leak the shader's LEAK. Faces at rock or bodies aren't in the list: their velocity is set. -/

structure Grid where
  nc : Nat
  nf : Nat
  a : Nat → Nat
  c : Nat → Nat
  wa : Nat → Rat
  wc : Nat → Rat
  u : Nat → Rat
  s : Nat → Rat
  leak : Rat

variable (g : Grid)

/-- The pressure difference a face feels: what grid_project takes off its velocity. -/
def Grid.grad (p : Nat → Rat) (f : Nat) : Rat := g.wc f * p (g.c f) - g.wa f * p (g.a f)
/-- p·A q: the equations' matrix between two pressures (the leak on its diagonal). -/
def Grid.form (p q : Nat → Rat) : Rat :=
  sum g.nf (fun f => g.grad p f * g.grad q f) + g.leak * sum g.nc (fun i => p i * q i)
/-- b·p: the right-hand side, what the faces let out (with the sign of the solve) and the push. -/
def Grid.rhs (p : Nat → Rat) : Rat := sum g.nf (fun f => g.u f * g.grad p f) + sum g.nc (fun i => g.s i * p i)
/-- The energy every step of the solve lowers. -/
def Grid.J (p : Nat → Rat) : Rat := g.form p p / 2 - g.rhs p
/-- The residual b - A p, summed along a direction d. -/
def Grid.res (p d : Nat → Rat) : Rat := g.rhs d - g.form p d

theorem grad_move (p d : Nat → Rat) (t : Rat) (f : Nat) :
    g.grad (fun i => p i + t * d i) f = g.grad p f + t * g.grad d f := by
  unfold Grid.grad; grind

theorem form_self_move (p d : Nat → Rat) (t : Rat) :
    g.form (fun i => p i + t * d i) (fun i => p i + t * d i) = g.form p p + 2 * t * g.form p d + t * t * g.form d d := by
  unfold Grid.form
  have h1 : sum g.nf (fun f => g.grad (fun i => p i + t * d i) f * g.grad (fun i => p i + t * d i) f)
      = sum g.nf (fun f => g.grad p f * g.grad p f) + 2 * t * sum g.nf (fun f => g.grad p f * g.grad d f)
        + t * t * sum g.nf (fun f => g.grad d f * g.grad d f) := by
    rw [← sum_mul, ← sum_mul, ← sum_add, ← sum_add]
    apply sum_congr; intro f; rw [grad_move]; grind
  have h2 : sum g.nc (fun i => (p i + t * d i) * (p i + t * d i))
      = sum g.nc (fun i => p i * p i) + 2 * t * sum g.nc (fun i => p i * d i) + t * t * sum g.nc (fun i => d i * d i) := by
    rw [← sum_mul, ← sum_mul, ← sum_add, ← sum_add]
    apply sum_congr; intro i; grind
  rw [h1, h2]; grind

theorem form_move (p d q : Nat → Rat) (t : Rat) :
    g.form (fun i => p i + t * d i) q = g.form p q + t * g.form d q := by
  unfold Grid.form
  have h1 : sum g.nf (fun f => g.grad (fun i => p i + t * d i) f * g.grad q f)
      = sum g.nf (fun f => g.grad p f * g.grad q f) + t * sum g.nf (fun f => g.grad d f * g.grad q f) := by
    rw [← sum_mul, ← sum_add]; apply sum_congr; intro f; rw [grad_move]; grind
  have h2 : sum g.nc (fun i => (p i + t * d i) * q i) = sum g.nc (fun i => p i * q i) + t * sum g.nc (fun i => d i * q i) := by
    rw [← sum_mul, ← sum_add]; apply sum_congr; intro i; grind
  rw [h1, h2]; grind

theorem rhs_move (p d : Nat → Rat) (t : Rat) : g.rhs (fun i => p i + t * d i) = g.rhs p + t * g.rhs d := by
  unfold Grid.rhs
  have h1 : sum g.nf (fun f => g.u f * g.grad (fun i => p i + t * d i) f)
      = sum g.nf (fun f => g.u f * g.grad p f) + t * sum g.nf (fun f => g.u f * g.grad d f) := by
    rw [← sum_mul, ← sum_add]; apply sum_congr; intro f; rw [grad_move]; grind
  have h2 : sum g.nc (fun i => g.s i * (p i + t * d i)) = sum g.nc (fun i => g.s i * p i) + t * sum g.nc (fun i => g.s i * d i) := by
    rw [← sum_mul, ← sum_add]; apply sum_congr; intro i; grind
  rw [h1, h2]; grind

/-- A step of size t along any direction d. -/
theorem J_move (p d : Nat → Rat) (t : Rat) :
    g.J (fun i => p i + t * d i) = g.J p + t * t * g.form d d / 2 - t * g.res p d := by
  unfold Grid.J Grid.res; rw [form_self_move, rhs_move]; grind

/-- Over-relaxing along d, by omega times the step that solves it exactly, lowers the energy for any omega in [0, 2]. -/
theorem move_lowers (p d : Nat → Rat) (w : Rat) (hd : 0 < g.form d d) (h0 : 0 ≤ w) (h2 : w ≤ 2) :
    g.J (fun i => p i + w * (g.res p d / g.form d d) * d i) ≤ g.J p := by
  rw [J_move]
  generalize g.res p d = r at *
  generalize g.form d d = D at *
  have hq : r = r / D * D := (Rat.div_mul_cancel (by grind)).symm
  generalize r / D = q at *
  have hp : 0 ≤ w * (2 - w) * (q * q * D) :=
    Rat.mul_nonneg (Rat.mul_nonneg h0 (by grind)) (Rat.mul_nonneg (sq_nonneg q) (by grind))
  subst hq; grind

/-- One cell of grid_pressure: d is 1 in that cell and 0 elsewhere, so form d d is its open faces plus the leak and
    res p d its residual. Holds because no two cells that share a face move at once (colours in a tile, colours of tiles). -/
theorem relax_lowers (p : Nat → Rat) (i : Nat) (w : Rat) (h0 : 0 ≤ w) (h2 : w ≤ 2)
    (hd : 0 < g.form (fun k => if k = i then 1 else 0) (fun k => if k = i then 1 else 0)) :
    g.J (fun k => p k + w * (g.res p (fun k => if k = i then 1 else 0) /
      g.form (fun k => if k = i then 1 else 0) (fun k => if k = i then 1 else 0)) * (if k = i then 1 else 0)) ≤ g.J p :=
  move_lowers g p _ w hd h0 h2

/-- One tile of grid_coarse: d is 1 in the tile's water and 0 elsewhere. Its form d d is COARSE_D (links out of the tile,
    links to air, the leak). -/
theorem coarse_lowers (p : Nat → Rat) (tile : Nat → Bool) (w : Rat) (h0 : 0 ≤ w) (h2 : w ≤ 2)
    (hd : 0 < g.form (fun k => if tile k then 1 else 0) (fun k => if tile k then 1 else 0)) :
    g.J (fun k => p k + w * (g.res p (fun k => if tile k then 1 else 0) /
      g.form (fun k => if tile k then 1 else 0) (fun k => if tile k then 1 else 0)) * (if tile k then 1 else 0)) ≤ g.J p :=
  move_lowers g p _ w hd h0 h2

/-- grid_coarse never sees the fine residual again: it takes each move off the tiles' residuals through their links,
    which is the same number. -/
theorem coarse_residual (p d q : Nat → Rat) (t : Rat) :
    g.res (fun i => p i + t * d i) q = g.res p q - t * g.form d q := by
  unfold Grid.res; rw [form_move]; grind

/-- grid_scale: keeping k of last substep's pressure, between none and b·p / p·Ap, starts the solve at or below 0. -/
theorem warm_start (p : Nat → Rat) (k : Rat) (h0 : 0 ≤ k) (hk : k * g.form p p ≤ g.rhs p) (hp : 0 ≤ g.form p p) :
    g.J (fun i => 0 + k * p i) ≤ 0 := by
  rw [J_move]
  have hz : g.J (fun _ => 0) = 0 ∧ g.res (fun _ => 0) p = g.rhs p := by
    have e1 : sum g.nf (fun f => g.grad (fun _ => 0) f * g.grad (fun _ => 0) f) = 0 * sum g.nf (fun _ => 0) := by
      rw [← sum_mul]; apply sum_congr; intro f; unfold Grid.grad; grind
    have e2 : sum g.nc (fun _ => (0 : Rat) * 0) = 0 * sum g.nc (fun _ => 0) := by
      rw [← sum_mul]
    have e3 : sum g.nf (fun f => g.u f * g.grad (fun _ => 0) f) = 0 * sum g.nf (fun _ => 0) := by
      rw [← sum_mul]; apply sum_congr; intro f; unfold Grid.grad; grind
    have e4 : sum g.nc (fun i => g.s i * 0) = 0 * sum g.nc (fun _ => 0) := by
      rw [← sum_mul]; apply sum_congr; intro i; grind
    have e5 : sum g.nf (fun f => g.grad (fun _ => 0) f * g.grad p f) = 0 * sum g.nf (fun _ => 0) := by
      rw [← sum_mul]; apply sum_congr; intro f; unfold Grid.grad; grind
    have e6 : sum g.nc (fun i => 0 * p i) = 0 * sum g.nc (fun _ => 0) := by
      rw [← sum_mul]; apply sum_congr; intro i; grind
    constructor
    · unfold Grid.J Grid.form Grid.rhs; rw [e1, e2, e3, e4]; grind
    · unfold Grid.res Grid.form; rw [e5, e6]; grind
  rw [hz.1, hz.2]
  have h1 := Rat.mul_nonneg h0 (show 0 ≤ g.rhs p - k * g.form p p by grind)
  have h2 := Rat.mul_nonneg (Rat.mul_nonneg h0 h0) hp
  grind

theorem leak_le_form (p : Nat → Rat) : g.leak * sum g.nc (fun i => p i * p i) ≤ g.form p p := by
  have := sum_nonneg g.nf (fun f => g.grad p f * g.grad p f) (fun f => sq_nonneg _)
  unfold Grid.form; grind

/-- The faces' energy (half their speeds squared) after grid_project takes the pressure off, against before: the solve's
    J, what the push does, and less the leak's share. -/
theorem projection_energy (p : Nat → Rat) :
    sum g.nf (fun f => (g.u f - g.grad p f) * (g.u f - g.grad p f)) / 2 =
      sum g.nf (fun f => g.u f * g.u f) / 2 + g.J p + sum g.nc (fun i => g.s i * p i)
        - g.leak * sum g.nc (fun i => p i * p i) / 2 := by
  have h : sum g.nf (fun f => (g.u f - g.grad p f) * (g.u f - g.grad p f)) =
      sum g.nf (fun f => g.u f * g.u f) + (-2) * sum g.nf (fun f => g.u f * g.grad p f)
        + sum g.nf (fun f => g.grad p f * g.grad p f) := by
    rw [← sum_mul, ← sum_add, ← sum_add]; apply sum_congr; intro f; grind
  rw [h]; unfold Grid.J Grid.form Grid.rhs; grind

/-- So where no cell is overfull, a solve stopped anywhere at or below 0 never adds motion. -/
theorem projection_adds_nothing (p : Nat → Rat) (hJ : g.J p ≤ 0) (hl : 0 ≤ g.leak) (hs : ∀ i, g.s i = 0) :
    sum g.nf (fun f => (g.u f - g.grad p f) * (g.u f - g.grad p f)) ≤ sum g.nf (fun f => g.u f * g.u f) := by
  have h := projection_energy g p
  have hz : sum g.nc (fun i => g.s i * p i) = 0 * sum g.nc (fun _ => 0) := by
    rw [← sum_mul]; apply sum_congr; intro i; rw [hs i]; grind
  have hn := Rat.mul_nonneg hl (sum_nonneg g.nc (fun i => p i * p i) (fun i => sq_nonneg _))
  rw [hz] at h; grind

/-- And the pressure is bounded wherever the solve stops: leak² times the sum of p² is at most 4 times that of b² (b: any
    right-hand side written per cell). Water shut in by rock had no bound before the leak. -/
theorem pressure_bounded (p b : Nat → Rat) (hl : 0 < g.leak) (hJ : g.J p ≤ 0)
    (hb : g.rhs p = sum g.nc (fun i => b i * p i)) :
    g.leak * g.leak * sum g.nc (fun i => p i * p i) ≤ 4 * sum g.nc (fun i => b i * b i) := by
  have h1 := leak_le_form g p
  have h2 : g.leak * sum g.nc (fun i => p i * p i) ≤ 2 * sum g.nc (fun i => b i * p i) := by
    unfold Grid.J at hJ; rw [hb] at hJ; grind
  have h3 : 4 * g.leak * sum g.nc (fun i => b i * p i) ≤
      g.leak * g.leak * sum g.nc (fun i => p i * p i) + 4 * sum g.nc (fun i => b i * b i) := by
    rw [← sum_mul, ← sum_mul, ← sum_mul, ← sum_add]
    apply sum_le; intro i
    have := sq_nonneg (g.leak * p i - 2 * b i); grind
  have h4 := Rat.mul_nonneg (a := g.leak) (by grind)
    (show 0 ≤ 2 * sum g.nc (fun i => b i * p i) - g.leak * sum g.nc (fun i => p i * p i) by grind)
  grind

/-! ### Moving the water (grid_move) -/

/-- What a cell gives in all: fill times its faces' outflow, at most all of it. -/
def given (f r : Rat) : Rat := f * min r 1
/-- What one face takes of it: its own flow v dt over the limit (max (r, 1)). -/
def share (f r v : Rat) : Rat := f * v / max r 1

/-- The four faces' shares are what the cell gave: the volume is kept. -/
theorem shares_sum (f a b c d : Rat) :
    share f (a + b + c + d) a + share f (a + b + c + d) b + share f (a + b + c + d) c + share f (a + b + c + d) d
      = given f (a + b + c + d) := by
  unfold share given
  generalize hr : a + b + c + d = r
  have e : f * a / max r 1 + f * b / max r 1 + f * c / max r 1 + f * d / max r 1 = f * (r / max r 1) := by
    simp only [Rat.div_def]; grind
  rw [e]
  rcases Rat.le_total (a := r) (b := 1) with h | h
  · rw [show max r 1 = 1 by grind, show min r 1 = r by grind]; grind
  · rw [show max r 1 = r by grind, show min r 1 = 1 by grind, Rat.div_def, Rat.mul_inv_cancel r (by grind)]

/-- A cell never gives more than it has. -/
theorem keeps_nonneg (f r : Rat) (hf : 0 ≤ f) : 0 ≤ f - given f r := by
  unfold given
  have := Rat.mul_nonneg hf (show 0 ≤ 1 - min r 1 by grind); grind

/-- room_for: how much of a flow a cell takes by what it holds. Both cells of a face work it out from the same fill, so
the shares above are still what the cell gave, with each face's v times its room. -/
def room (f : Rat) : Rat := max 0 (min 1 ((2 - f) * 4 / 3))

/-- It only ever makes a flow smaller, never turns it round. -/
theorem room_bounds (f : Rat) : 0 ≤ room f ∧ room f ≤ 1 := by
  unfold room; grind

/-- A cell holding two cells' water takes none: from there it only gives. -/
theorem room_full (f : Rat) (h : 2 ≤ f) : room f = 0 := by
  unfold room; grind

/-- Where water (w) can be after n moves: each takes it at most one cell along a row or a column. -/
def Reach (w : Nat → Prop) : Nat → Nat → Prop
  | 0, x => w x
  | n + 1, x => Reach w n x ∨ Reach w n (x + 1) ∨ (0 < x ∧ Reach w n (x - 1))

theorem reach_near (w : Nat → Prop) (n x : Nat) (h : Reach w n x) : ∃ y, w y ∧ x ≤ y + n ∧ y ≤ x + n := by
  induction n generalizing x with
  | zero => exact ⟨x, h, by omega, by omega⟩
  | succ n ih =>
    rcases h with h | h | ⟨_, h⟩ <;> obtain ⟨y, hw, h1, h2⟩ := ih _ h <;> exact ⟨y, hw, by omega, by omega⟩

/-- The lists of busy tiles (grid_blocks, grid_lists) take every 8-cell block with water and the blocks next to it, and
last FL_LIST_STEPS = 8 moves: no water is ever in a block that was left out. -/
theorem lists_cover (w : Nat → Prop) (n x : Nat) (hn : n ≤ 8) (h : Reach w n x) :
    ∃ y, w y ∧ x / 8 ≤ y / 8 + 1 ∧ y / 8 ≤ x / 8 + 1 := by
  obtain ⟨y, hw, h1, h2⟩ := reach_near w n x h
  exact ⟨y, hw, by omega, by omega⟩

/-- settle: what a pair's upper cell gives the lower one (the shader's; both cells work out the same number). -/
def settle (fa fc : Rat) (rests : Bool) (rate : Rat) : Rat :=
  rate * ((if rests then min fa (max (1 - fc) 0) else 0) - min (max (fc - 1) 0) (max (1 - fa) 0))

/-- The most it takes from the upper cell, and from the lower. -/
theorem settle_bounds (fa fc rate : Rat) (rests : Bool) (ha : 0 ≤ fa) (hc : 0 ≤ fc) (hr : 0 ≤ rate) :
    settle fa fc rests rate ≤ rate * fa ∧ -(rate * fc) ≤ settle fa fc rests rate := by
  unfold settle
  have h1 := Rat.mul_nonneg hr (show 0 ≤ fa - ((if rests then min fa (max (1 - fc) 0) else 0)
    - min (max (fc - 1) 0) (max (1 - fa) 0)) by grind)
  have h2 := Rat.mul_nonneg hr (show 0 ≤ fc + ((if rests then min fa (max (1 - fc) 0) else 0)
    - min (max (fc - 1) 0) (max (1 - fa) 0)) by grind)
  grind

/-- A cell settling with the cell above and the cell below at once, at the shader's rate (0.45), stays at or above 0. -/
theorem settle_nonneg (above f below : Rat) (r1 r2 : Bool) (ha : 0 ≤ above) (hf : 0 ≤ f) (hb : 0 ≤ below) :
    0 ≤ f + settle above f r1 (45 / 100) - settle f below r2 (45 / 100) := by
  have h1 := (settle_bounds above f (45 / 100) r1 ha hf (by grind)).2
  have h2 := (settle_bounds f below (45 / 100) r2 hf hb (by grind)).1
  grind

/-! ### The particles -/

/-- One substep of an oscillation of the water: x the displacement, v the velocity times dt, k = (dt w)² with w its
    frequency. Forces come from where the step ahead takes it (sph_predict), as fluid_sph.bento does. -/
def stepV (k x v : Rat) : Rat := v - k * (x + v)
def stepX (k x v : Rat) : Rat := x + stepV k x v

/-- Its energy falls by the factor 1 - k each substep, exactly. So with dt at most 1 / w (k ≤ 1) pressure can't feed
    itself: demo_substep_rate picks dt from the speed of sound and the kernel. -/
theorem explicit_damps (k x v : Rat) :
    k * (stepX k x v * stepX k x v) + (1 - k) * (stepV k x v * stepV k x v) = (1 - k) * (k * (x * x) + (1 - k) * (v * v)) := by
  unfold stepX stepV; grind

theorem explicit_stable (k x v : Rat) (h0 : 0 ≤ k) (h1 : k ≤ 1) :
    k * (stepX k x v * stepX k x v) + (1 - k) * (stepV k x v * stepV k x v) ≤ k * (x * x) + (1 - k) * (v * v) := by
  rw [explicit_damps]
  have e := Rat.add_nonneg (Rat.mul_nonneg h0 (sq_nonneg x)) (Rat.mul_nonneg (show 0 ≤ 1 - k by grind) (sq_nonneg v))
  have := Rat.mul_nonneg h0 e
  grind

/-- Past that it does blow up: at k = 4 one step takes rest at 1 to -3, further off than it started. -/
theorem too_long_grows : stepX 4 1 0 = -3 := by unfold stepX stepV; grind

end Ek.Fluid
