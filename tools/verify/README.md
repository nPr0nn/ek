# tools/verify

Lean 4 proofs of ek's integer cores: `ek_mul_ok`, the arena's alignment and overflow checks, the audio rings'
index math, generational handles, sort keys, lane ranges, the GPU's transient allocator, the physics pair key;
and, over exact rationals, what keeps sample 33's water stable (`Ek/Fluid.lean`).
Model checks (exhaustive over small sizes, run compiled with `native_decide`): the lane barrier with assists, the
physics pair set. Each C function is quoted, mirrored as a Lean model over `BitVec` (C's unsigned
arithmetic), and proved for every input, mostly with `bv_decide`. Lean's standard library only: no Mathlib,
nothing to download.

```sh
tools/verify/run.sh     # lake build: checks every proof (about 25 seconds)
```

What is proved is listed at the top of each file in `Ek/`.
