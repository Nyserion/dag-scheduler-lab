# Change and release checks

For a scheduling-policy change:

1. State which information the policy may use. A release-constrained simulation with the full DAG available is an offline comparison, not evidence of online performance.
2. Freeze the generator, seed, cases, device budgets and metric before the comparison. Give both policies exactly the same graph and resources. Keep tuning cases separate from any cases described as held out.
3. Validate every schedule. Reject illegal candidates; record errors rather than removing inconvenient cases. Check a dependency crossing an event boundary, a tight memory limit and a tight slot limit separately.
4. Report absolute makespans, wins/ties/losses, the scope of the workload and the precise aggregation. Relative change in the sum is not the unweighted mean per-case change. Wall-clock runtime and simulated makespan are different metrics.
5. Run the CLI examples from a fresh checkout. For a release, check the CI runs for the actual revision on every advertised platform. Do not mark a target supported solely because a workflow entry exists.
6. In the release notes give the commit or tag, compiler and build configuration; list changes to the input format, event ordering and tie-break rules. Check that all added examples and data are redistributable.
