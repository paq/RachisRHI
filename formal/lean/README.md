# Minimum timeline waits

Given fixed queue assignments, submission order, allowed wait points and resource
checks, how few explicit timeline waits preserve **every possible set of completed
points**? [Schedule.optimal](Rhi/Schedule.lean) proves that minimizing each
submission independently minimizes the total over any finite schedule. It also
detects infeasibility.

The Lean project uses only the pinned Lean 4 distribution. Run from this directory
with Elan installed.

```sh
lake build
lake env lean Explore.lean
```

[Explore.lean](Explore.lean) is a worked example in Japanese. It evaluates the
optimizer and prints the axioms used by the main proofs.

## A wait can serve two purposes

A Copy point C maps a sparse buffer. A Compute point K waits on C. Graphics
uses the mapping and must also preserve the completion order of the original
wait list [C, K].

| Graphics waits | Same completion behavior | Passes the D3D12 mapping check |
| --- | --- | --- |
| [] | No | No |
| [C] | No | Yes |
| [K] | Yes | No |
| [C, K] | Yes | Yes |

Waiting for K implies completion of C. The [sparse mapping check](../../src/D3D12/D3D12Queue.cpp)
in `validateSparseMappingDependencies` looks for a wait on the **mapping queue**
at or beyond the mapping point. The [WARP test](../../tests/d3d12/memory/SparseBufferContractTests.cpp)
exercises the last column. The middle column follows from the model. In particular,
[C] permits Graphics to retire with K still pending.

## Proof outline

1. [Trace](Rhi/Trace.lean) constructs the completion order from queue order and
   waits on previously issued points. A cut is a set of completed points closed
   under predecessors. [Execution](Rhi/Execution.lean) proves that every cut of a
   generated trace is reachable by retiring one enabled point at a time, and conversely.
2. [Completion](Rhi/Completion.lean) constructs the least cut satisfying a wait
   list and the target queue's earlier work. If one list fails to force a point
   in the other, its least cut distinguishes the two lists.
3. [Minimum](Rhi/Minimum.lean) drops any allowed point outside the original least
   cut. Waiting for such a point could delay completion. Within each remaining
   queue, replacing a point by the latest eligible one preserves monotonically
   increasing threshold checks. Earlier work on the target queue is implicit.
   Only two other queues remain. Every valid solution therefore has a representative
   no longer than itself among four candidates, including the empty list.
4. [Schedule](Rhi/Schedule.lean) compares cuts of the full traces. Any difference
   at a prefix remains observable by leaving all later points unfinished. Conversely,
   equivalent choices yield the same history for the next submit. The local
   minima add up. [Examples](Rhi/Examples.lean) proves exact costs of two and
   three waits for the same four submissions under different checks.

## Scope

- The cost is the number of entries passed to [submit](../../include/Rachis/Device.h).
  The model has three logical queues, one device, unbounded natural timeline
  values and a fixed order of point issuance. A batch sharing a point counts as
  one event. Use the original list as the pool to restrict choices to existing
  points. Order and duplicate entries do not affect the modeled checks.
- Each resource check lists alternative queue thresholds. A threshold on the
  target queue is satisfied implicitly. Each other threshold needs an explicit wait
  on its own queue with sufficient value. All checks must pass. The reference
  supplies the completion order. The chosen plan must meet the checks. Inputs
  such as residency thresholds must be fixed in advance.
- [QueueTimeline.tla](../tla/QueueTimeline.tla) also covers bounded slots, fence
  exhaustion and recycling. This Lean model focuses on successful logical
  completion steps. It omits native queue aliasing, execution stages, memory
  visibility, host observations, device loss and elapsed time. It does not
  verify the C++ implementation or authorize removal of resource barriers.
