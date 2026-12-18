# RHI proofs in Lean

The project uses only the pinned Lean 4 distribution. Run from this directory
with Elan installed.

```sh
lake build
lake env lean Explore.lean
lake env lean ExploreRetirement.lean
```

The two worked examples are in Japanese. [Explore.lean](Explore.lean) minimizes
GPU waits. [ExploreRetirement.lean](ExploreRetirement.lean) minimizes host
completion queries. Both print the axioms of their main theorems.
To replay the compiled proofs with Lean's kernel, run `lake env leanchecker -v Rhi`.
Use `lake env leanchecker --fresh Rhi` to include imported declarations in an
initially empty environment.

## Minimum timeline waits

Given fixed queue assignments, submission order, allowed wait points and resource
checks, how few explicit timeline waits preserve **every possible set of completed
points**? [Schedule.optimal](Rhi/Schedule.lean) proves that minimizing each
submission independently minimizes the total over any finite schedule. It also
detects infeasibility.

### A wait can serve two purposes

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

### Proof outline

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

### Wait cost and constraints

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

## Minimum host completion queries

Suppose Graphics submits a batch G₁ with a retirement fence, followed by a
synchronization-only point G₂ without one. Compute submits K waiting for G₂.
K confirms G₂'s GPU signal. The host can still be waiting for G₁'s fence.
A complete G₁ and a complete K together establish completion of G₂.

The [example](Rhi/RetirementExamples.lean) has exactly five possible host
completion sets at a single instant. They are ∅, {G₁}, {G₁, G₂}, {K} and
{G₁, G₂, K}. The union of {G₁} and {K} is absent. Downward-closed sets of
any binary relation are closed under union, so no order on these three
points alone captures the host results.

### Model and proofs

1. [Retirement](Rhi/Retirement.lean) adds a fixed set of retirement fences.
   The signals form a reachable GPU cut. Each fence may clear independently
   after its signal. A host report for a point requires its signal and all
   fences up through that value on its own logical queue. `inference` gives
   an exact test for what follows from positive reports. At most two reports
   suffice per conclusion, one for the signal and one for the local fences.
2. [HostOrder](Rhi/HostOrder.lean) proves exactly when a binary relation on
   the submitted points suffices. It fails precisely when an unfenced point
   follows a fenced point on its queue and precedes a point on another
   queue. The latter dependency may be transitive.
3. [Reports](Rhi/Reports.lean) checks sequential complete and pending reports.
   `acceptsLog` remembers completions and rejects any later pending report
   contradicted by them. Every inconsistent log has an inconsistent subsequence
   of at most three reports. Checking all pairs suffices exactly when the
   single-instant reports admit the binary representation above.
4. For a fixed list of uses, [HostQueues](Rhi/HostQueues.lean) takes the
   GPU-maximal uses and every fence in the local prefix of any use.
   [Thresholds](Rhi/Thresholds.lean) proves that the largest such value per
   queue is the lowest exact threshold. The highest is the largest value
   implied by all uses being complete. Choose independently within these
   bounds. Zero skips that queue.
5. [Poll](Rhi/Poll.lean) counts one read of a logical queue's completed value
   as one operation. `checklist` uses the lower bounds. Even adaptive decision
   trees must read every selected queue on the same successful input. Omitting
   one hides a failure with identical answers everywhere else.
   [Progress](Rhi/Progress.lean) preserves this worst-case optimum while work
   progresses. Each read must lie between the initial and final completion
   values of its queue. Success guarantees completion at the end. Failure
   implies at least one use was pending at the start.
6. [Visibility](Rhi/Visibility.lean) compares families of possible host reports
   for fixed queue assignments, values and fences. They agree exactly when GPU
   reachability agrees from every **unfenced** source point. Preserving GPU
   cuts preserves host reports. Comparing reports alone can miss a lost wait.
   Any distinction expressible by sequential status logs can already be made
   by two complete reports followed by a pending report, allowing repetition.
   This compares possible logs, without timing or interventions.

### Vulkan correspondence

[The queue manager](../../src/Vulkan/VulkanQueues.cpp) optionally checks
retirement fences. [The runtime](../../src/Vulkan/VulkanRuntime.cpp) enables
this for MoltenVK. [FenceScan](Rhi/FenceScan.lean) models `retiredValue`,
zero-timeout `waitRetirementFencesFor` and the prefix removed by `collectQueue`.
It assumes sorted positive values, stable successful reads and matching sets
of blocked values. Equal values may repeat. Placing the batch fence on the
first entry makes the collected prefix agree with the reported value.
`Models.between` also bounds a scan whose samples change monotonically.

The [contract test](../../tests/vulkan/internals/VulkanValidUsageContractTests.cpp)
with tags `[vulkan][vuid][retirement][timeline]` drives the real queue manager
through a scripted Vulkan dispatch table. It checks the three query paths
and the lifetime of objects retained by the first and last entries in two
batches. The script controls signals and fences independently within the
model. A native driver need not realize every modeled state.

## Scope

These proofs assume a fixed successful submission history on one device.
Shared timelines between devices require additional evidence that the imported
threshold really orders their signals. A local queue value cannot establish
that assumption on its own.
Host polling decides whether all listed uses report complete. It requires a
complete list of relevant uses and does not measure retry counts or time.
The proofs cover neither the full C++ implementation nor native queue
aliasing, memory visibility, execution stages or device loss. The existing
[retention and synchronization rules](../../docs/using.md) still apply.
[QueueTimeline.tla](../tla/QueueTimeline.tla) also covers bounded slots,
fence exhaustion and recycling.
