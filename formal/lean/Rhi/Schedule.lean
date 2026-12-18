import Rhi.Minimum
import Rhi.Trace

namespace Rhi

/-- Queue choices, available points and resource checks are fixed for each submit. -/
inductive Schedule : Type → Type 1 where
  | stop {P : Type} : Schedule P
  | step {P : Type} (target : Queue) (original pool : List P) (checks : List (List P))
      (rest : Schedule (Option P)) : Schedule P

inductive Plan : Type → Type 1 where
  | stop {P : Type} : Plan P
  | step {P : Type} (waits : List P) (rest : Plan (Option P)) : Plan P

def Plan.cost {P : Type} : Plan P → Nat
  | .stop => 0
  | .step waits rest => waits.length + rest.cost

namespace Schedule

/-- Only the sets of possible completions at the end are compared.
    No intermediate equality is required by this specification. -/
inductive Matches : {P : Type} → Schedule P → Trace P → Trace P → Plan P → Prop where
  | stop {P : Type} {t u : Trace P} (same : t.SameCuts u) : Matches .stop t u .stop
  | step {P : Type} {t u : Trace P} {q : Queue} {original pool waits : List P}
      {checks : List (List P)} {rest : Schedule (Option P)} {tail : Plan (Option P)}
      (allowed : waits ⊆ pool)
      (accepted : (u.history q).Accepts checks waits)
      (later : Matches rest (t.submit q original) (u.submit q waits) tail) :
      Matches (.step q original pool checks rest) t u (.step waits tail)

variable {P : Type}

/-- A future submit cannot repair a difference visible at an earlier point. -/
theorem Matches.same_prefix {s : Schedule P} {t u : Trace P} {p : Plan P}
    (ok : s.Matches t u p) : t.SameCuts u := by
  induction ok with
  | stop same => exact same
  | step _ _ _ ih => exact ih.prefix_eq

theorem step_iff {t : Trace P} {q : Queue} {original pool : List P} {checks : List (List P)}
    {rest : Schedule (Option P)} {p : Plan P} :
    Matches (.step q original pool checks rest) t t p ↔
    ∃ waits tail, p = .step waits tail ∧ (t.history q).Valid original pool checks waits ∧
      rest.Matches (t.submit q original) (t.submit q original) tail := by
  constructor
  · intro ok
    cases ok with
    | step allowed accepted later =>
      have eq := later.same_prefix.submit_eq
      exact ⟨_, _, rfl, ⟨allowed, (t.submit_eq_iff).mp eq, accepted⟩, eq.symm ▸ later⟩
  · rintro ⟨waits, tail, rfl, ⟨allowed, equiv, accepted⟩, later⟩
    apply Matches.step allowed accepted
    rw [← (t.submit_eq_iff).mpr equiv]
    exact later

def optimize {P : Type} : Schedule P → Trace P → Option (Plan P)
  | .stop, _ => some .stop
  | .step q original pool checks rest, t =>
    match (t.history q).minimize original pool checks, rest.optimize (t.submit q original) with
    | some waits, some tail => some (.step waits tail)
    | _, _ => none

def Optimal (s : Schedule P) (t : Trace P) : Option (Plan P) → Prop
  | none => ∀ p, ¬s.Matches t t p
  | some p => s.Matches t t p ∧ ∀ other, s.Matches t t other → p.cost ≤ other.cost

/-- Local minimization yields the global minimum under final-history equivalence. -/
theorem optimal (s : Schedule P) (t : Trace P) : s.Optimal t (s.optimize t) := by
  induction s with
  | stop => exact ⟨Matches.stop (fun _ => Iff.rfl), fun _ _ => Nat.zero_le _⟩
  | step q original pool checks rest ih =>
    have tail := ih (t.submit q original)
    cases hm : (t.history q).minimize original pool checks with
    | none =>
      simp only [optimize, hm, Optimal]
      intro other ok
      obtain ⟨ws, _, _, hv, _⟩ := step_iff.mp ok
      exact ((t.history q).impossible_iff.mp hm) ⟨ws, hv⟩
    | some waits =>
      obtain ⟨valid, _, least⟩ := (t.history q).minimum hm
      cases ht : rest.optimize (t.submit q original) with
      | none =>
        rw [ht] at tail
        simp only [optimize, hm, ht, Optimal]
        intro other ok
        obtain ⟨_, suffix, _, _, hs⟩ := step_iff.mp ok
        exact tail suffix hs
      | some best =>
        rw [ht] at tail
        simp only [optimize, hm, ht, Optimal]
        refine ⟨step_iff.mpr ⟨waits, best, rfl, valid, tail.1⟩, ?_⟩
        intro other ok
        obtain ⟨ws, suffix, rfl, hv, hs⟩ := step_iff.mp ok
        exact Nat.add_le_add (least ws hv) (tail.2 suffix hs)

def MinimumCost (s : Schedule P) (t : Trace P) (n : Nat) : Prop :=
  (∃ p, s.Matches t t p ∧ p.cost = n) ∧ ∀ p, s.Matches t t p → n ≤ p.cost

/-- Turn a concrete cost evaluation into an attainable lower bound. -/
theorem cost_spec {s : Schedule P} {t : Trace P} {n : Nat}
    (result : (s.optimize t).map Plan.cost = some n) : s.MinimumCost t n := by
  have opt := s.optimal t
  cases he : s.optimize t with
  | none => simp [he] at result
  | some p =>
    rw [he] at opt
    simp only [he, Option.map_some, Option.some.injEq] at result
    exact ⟨⟨p, opt.1, result⟩, result ▸ opt.2⟩

end Schedule
end Rhi
