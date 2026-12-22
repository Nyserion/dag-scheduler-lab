# Changelog

## 0.3.0
- Added an optional bounded serial-order recovery policy after a greedy memory stall.
- Added typed policy-stall exceptions and explicit search-budget diagnostics.
- Added 320 paired regression/independent comparisons and a documented prefetch limitation.
- Preserved successful greedy traces byte-for-byte at the logical field level.

## 0.2.0
- Added fixed-placement tensor simulator, including directed-link transfers and explicit source/destination tensor lifetimes.
- Added a separate CLI returning computation and transfer traces.
- Added independent trace validation, fixed workload tests, documented stalls and worked examples.
- Retained the existing offline and causally online APIs.

## 0.1.0
- Added memory/slot constrained DAG simulation and release-order and critical-path policies.
- Added causal incremental admission API and independent reproducible simulation tests.
