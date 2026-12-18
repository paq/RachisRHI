import Rhi.Schedule

namespace Rhi.Examples

-- C is a Copy mapping point. K is a Compute submit that waits on C.
abbrev PairPoint := Option (Option Empty)
def c : PairPoint := some none
def k : PairPoint := none
def relay := (Trace.empty.submit .copy []).submit .compute [none]
def graphics := relay.history .graphics

/-- Same completion behavior, different outcomes of the sparse mapping check. -/
theorem indirect_wait :
    graphics.Equivalent [c, k] [k] ∧
    graphics.Accepts [[c]] [c, k] ∧ ¬ graphics.Accepts [[c]] [k] := by
  rw [← graphics.sameCompletion_iff, ← graphics.admits_iff, ← graphics.admits_iff]
  decide

-- The converse deletion would allow Graphics to retire before Compute.
theorem direct_only :
    graphics.Accepts [[c]] [c] ∧
    ∃ d, graphics.Cut d ∧ History.Ready d [c] ∧ ¬ History.Ready d [c, k] := by
  refine ⟨graphics.admits_iff.mp (by decide), _, graphics.forced_cut [c],
    graphics.forced_ready [c], ?_⟩
  intro ready
  have absent : ¬graphics.forced [c] k := by decide
  exact absent (ready k (by simp))

-- Without the relay the two points are independent, even without checks.
def independent := ((Trace.empty.submit .copy []).submit .compute []).history .graphics
example : independent.minimize [c, k] [c, k] [] = some [k, c] := by decide

-- A later point on Copy would introduce an extra constraint on Graphics.
def withLaterCopy := (relay.submit .copy []).history .graphics
example : withLaterCopy.minimize [some c, some k] [none, some c, some k] [[some c]] =
    some [some k, some c] := by decide
example : withLaterCopy.minimize [some k] [none, some c, some k] [[none]] = none := by decide

-- An earlier Graphics submit already waited on K. Both points are now implicit.
def afterJoin := (relay.submit .graphics [k]).history .graphics
example : afterJoin.minimize [some c, some k] [some c, some k] [] = some [] := by decide
example : afterJoin.minimize [some c, some k] [some c, some k] [[some c]] =
    some [some c] := by decide
example : afterJoin.minimize [some c, some k] [some c] [[some c, some k]] =
    some [some c] := by decide

/-- Four submits. Seven listed waits include duplicates and inherited dependencies. -/
def frame (checks : List (List PairPoint)) : Schedule Empty :=
  .step .copy [] [] [] <|
  .step .compute [none, none] [none] [] <|
  .step .graphics [c, k, c] [c, k] checks <|
  .step .graphics [some c, some k] [some c, some k] [] .stop

theorem ordinary_minimum : (frame []).MinimumCost Trace.empty 2 :=
  Schedule.cost_spec (by decide)

theorem sparse_minimum : (frame [[c]]).MinimumCost Trace.empty 3 :=
  Schedule.cost_spec (by decide)

end Rhi.Examples
