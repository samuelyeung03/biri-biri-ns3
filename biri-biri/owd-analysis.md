# OWD Formula and Slot Distribution Analysis

## Parameters

| Symbol | Value | Source |
|--------|-------|--------|
| CI | 30 ms | `g_nbConnInterval = 24 × 1.25 ms` |
| K | 6 slots | `g_maxPeers + 1 = 6` |
| S (slot step) | 5 ms | `floor(CI / K / 1250) × 1250` |
| T_tx | ≈ 1.94 ms | `(200 + 7 + 26 + 10) × 8 / 1e6` at 1 Mbps |
| H | hops | measured per run |

---

## Per-hop waiting time

When a packet arrives at relay i at time t_i, it waits for the next CE of
the forward link (slot offset s_i), then departs at:

```
t_depart = ceil((t_i - s_i) / CI) × CI + s_i + T_tx
```

The waiting time at hop i is:

```
W_i = (s_i - s_{i-1} - T_tx + CI) mod CI
```

where Δs_i = s_i - s_{i-1} is the slot offset difference between consecutive
hops on the critical path.

---

## Three cases

### Best case — sequential slots (Δs = +S every hop)

```
W = S - T_tx = 5 - 1.94 ≈ 3.1 ms
E[OWD] = H × S = H × 5 ms
```

Perfect pipelining. 10 hops → **50 ms**.

### Worst case — same slot every hop (Δs = 0)

```
W = CI - T_tx = 30 - 1.94 ≈ 28.1 ms
E[OWD] = H × CI = H × 30 ms
```

Every hop waits a full CI. 10 hops → **300 ms**.

### Uniform random slots — Δs uniform over {0, S, 2S, 3S, 4S, 5S}

| Δs | W = (Δs - T_tx + CI) mod CI | P |
|----|------------------------------|---|
| 0 ms  | 28.1 ms | 1/6 |
| 5 ms  |  3.1 ms | 1/6 |
| 10 ms |  8.1 ms | 1/6 |
| 15 ms | 13.1 ms | 1/6 |
| 20 ms | 18.1 ms | 1/6 |
| 25 ms | 23.1 ms | 1/6 |

```
E[W] = (28.1 + 3.1 + 8.1 + 13.1 + 18.1 + 23.1) / 6 ≈ 15.6 ms
E[OWD] = H × (T_tx + E[W]) ≈ H × 17.5 ms
```

10 hops → **175 ms**.

---

## General formula

```
OWD = H × T_tx + Σ_{i=1}^{H} W_i

T_tx = (payload + FloodHeader + LL_overhead) × 8 / PHY_rate

W_i = (Δs_i - T_tx + CI) mod CI,   Δs_i = s_i - s_{i-1}

E[OWD] = H × (T_tx + E[W])
       ∈ [H × S,  H × CI]          (best to worst)
```

For uniform random slots:

```
E[W] = (CI/2) - T_tx + S/2
     = CI/2 - T_tx + CI/(2K)
     = CI × (K+1)/(2K) - T_tx
```

With CI=30ms, K=6, T_tx=1.94ms:

```
E[W] = 30 × 7/12 - 1.94 = 17.5 - 1.94 ≈ 15.6 ms  ✓
```

---

## Why observed OWD was lower than uniform-random prediction

Before the fix, `TryCreateDynamicLinks` scanned slots from 0 upward and
picked the first free one. Nodes closer to the source (lower index, placed
near (0,0)) connected first and received slot 0. The next node got slot 1,
and so on. The forward path src→dst therefore followed **increasing** slot
offsets, making Δs = +S (best case, W ≈ 3 ms) far more likely than Δs = 0
(worst case, W ≈ 28 ms).

**After the fix**, the first free slot is chosen starting from a random
offset r ∈ {0..K-1}, making the slot assignment uniform. The observed OWD
should converge toward the uniform-random prediction: **H × 17.5 ms**.

---

## Probability of each waiting time (uniform random)

Each hop independently draws Δs uniformly from {0, S, 2S, ..., (K-1)S}.
The waiting times are i.i.d., so by the Central Limit Theorem:

```
OWD ~ Normal(μ = H × (T_tx + E[W]),  σ² = H × Var[W])

Var[W] = E[W²] - E[W]²
       = (28.1² + 3.1² + 8.1² + 13.1² + 18.1² + 23.1²)/6 - 15.6²
       ≈ 82.5 ms²

σ[OWD] = sqrt(H × 82.5) ms
```

For H=10: σ ≈ 28.7 ms, so 95% of packets arrive within ±57 ms of the mean.

---

## Validation test

To confirm the fix works, compare:

| Condition | Expected E[OWD] at H=10 |
|-----------|------------------------|
| Greedy slots (before fix) | ~50–130 ms (biased toward best case) |
| Random slots (after fix)  | ~175 ms ± 57 ms |
| All same slot (Δs=0)      | ~300 ms |
