import Rhi.Completion

namespace Rhi

def Queue.others : Queue → Queue × Queue
  | .graphics => (.compute, .copy)
  | .compute => (.graphics, .copy)
  | .copy => (.graphics, .compute)

theorem Queue.trichotomy (q t : Queue) :
    q = t ∨ q = t.others.1 ∨ q = t.others.2 := by
  cases q <;> cases t <;> decide

namespace History

variable {P : Type} (h : History P)

/-- Only points already forced by the original may be used, even if the pool is larger. -/
def eligible (original pool : List P) : List P := pool.filter (h.forced original)

def latest (points : List P) (q : Queue) : List P :=
  ((points.filter fun x => h.queue x == q).maxOn? h.value).toList

def candidates (points : List P) : List (List P) :=
  let a := h.latest points h.target.others.1
  let b := h.latest points h.target.others.2
  [[], a, b, a ++ b]

def feasible (original pool : List P) (checks : List (List P)) : List (List P) :=
  (h.candidates (h.eligible original pool)).filter fun ws =>
    original.all (h.forced ws) && h.admits checks ws

def minimize (original pool : List P) (checks : List (List P)) : Option (List P) :=
  (h.feasible original pool checks).minOn? List.length

private theorem latest_subset (s : List P) (q : Queue) : h.latest s q ⊆ s :=
  fun _ hx => (List.mem_filter.mp (List.maxOn?_mem (Option.mem_toList.mp hx))).1

private theorem latest_length (s : List P) (q : Queue) : (h.latest s q).length ≤ 1 :=
  Option.length_toList_le

private theorem latest_covers {s : List P} {x : P} {q : Queue} (hx : x ∈ s) (hq : h.queue x = q) :
    ∃ y ∈ h.latest s q, h.queue y = h.queue x ∧ h.value x ≤ h.value y := by
  let ls := s.filter fun z => h.queue z == q
  have hm : x ∈ ls := List.mem_filter.mpr ⟨hx, by simp [hq]⟩
  have hn := List.ne_nil_of_mem hm
  refine ⟨ls.maxOn h.value hn, Option.mem_toList.mpr (List.maxOn?_eq_some_maxOn hn), ?_,
    List.le_apply_maxOn_of_mem hm⟩
  have hy : ls.maxOn h.value hn ∈ ls := List.maxOn_mem
  exact (eq_of_beq (List.mem_filter.mp hy).2).trans hq.symm

theorem candidate_bounds {s ws : List P} (hw : ws ∈ h.candidates s) :
    ws ⊆ s ∧ ws.length ≤ 2 := by
  have ha := h.latest_length s h.target.others.1
  have hb := h.latest_length s h.target.others.2
  simp only [candidates, List.mem_cons, List.not_mem_nil, or_false] at hw
  rcases hw with rfl | rfl | rfl | rfl
  · exact ⟨List.nil_subset _, Nat.zero_le _⟩
  · exact ⟨h.latest_subset _ _, by omega⟩
  · exact ⟨h.latest_subset _ _, by omega⟩
  · exact ⟨List.append_subset.mpr ⟨h.latest_subset _ _, h.latest_subset _ _⟩,
      by rw [List.length_append]; omega⟩

/-- Each wait is implicit or replaced by a point at least as late on its own queue. -/
private def Replaces (old new : List P) : Prop :=
  ∀ x ∈ old, h.queue x = h.target ∨
    ∃ y ∈ new, h.queue y = h.queue x ∧ h.value x ≤ h.value y

private theorem compress {s ws : List P} (sub : ws ⊆ s) :
    ∃ c ∈ h.candidates s, h.Replaces ws c ∧ c.length ≤ ws.length := by
  let a := h.latest s h.target.others.1
  let b := h.latest s h.target.others.2
  match ws with
  | [] => exact ⟨[], by simp [candidates], by simp [Replaces], Nat.le_refl _⟩
  | [x] =>
    have hx := sub (List.mem_singleton.mpr (rfl : x = x))
    rcases Queue.trichotomy (h.queue x) h.target with ht | ha | hb
    · exact ⟨[], by simp [candidates], by simp [Replaces, ht], Nat.zero_le _⟩
    · refine ⟨a, by simp [candidates, a], ?_, h.latest_length _ _⟩
      simpa [Replaces] using (Or.inr (h.latest_covers hx ha) :
        h.queue x = h.target ∨ _)
    · refine ⟨b, by simp [candidates, b], ?_, h.latest_length _ _⟩
      simpa [Replaces] using (Or.inr (h.latest_covers hx hb) :
        h.queue x = h.target ∨ _)
  | _ :: _ :: _ =>
    have hm : a ++ b ∈ h.candidates s := by simp [candidates, a, b]
    refine ⟨a ++ b, hm, ?_, Nat.le_trans (h.candidate_bounds hm).2 (by simp)⟩
    intro x hx
    rcases Queue.trichotomy (h.queue x) h.target with ht | ha | hb
    · exact .inl ht
    · obtain ⟨y, hy, he⟩ := h.latest_covers (sub hx) ha
      exact .inr ⟨y, List.mem_append.mpr (.inl hy), he⟩
    · obtain ⟨y, hy, he⟩ := h.latest_covers (sub hx) hb
      exact .inr ⟨y, List.mem_append.mpr (.inr hy), he⟩

private theorem replace_forced {a b : List P} (rep : h.Replaces a b)
    {x : P} (hx : h.forced a x) : h.forced b x := by
  apply h.forced_iff.mpr
  rcases h.forced_iff.mp hx with hi | ⟨y, hy, hxy⟩
  · exact .inl hi
  rcases rep y hy with ht | ⟨z, hz, he, hle⟩
  · exact .inl (h.closed hxy (h.own ht))
  · exact .inr ⟨z, hz, h.trans hxy (h.timeline he.symm hle)⟩

private theorem replace_accepts {a b : List P} {checks : List (List P)}
    (rep : h.Replaces a b) (ha : h.Accepts checks a) : h.Accepts checks b := by
  intro clause hc
  obtain ⟨d, hd, proof⟩ := ha clause hc
  refine ⟨d, hd, ?_⟩
  rcases proof with ht | ⟨x, hx, he, hdx⟩
  · exact .inl ht
  rcases rep x hx with ht | ⟨y, hy, he', hxy⟩
  · exact .inl (he.symm.trans ht)
  · exact .inr ⟨y, hy, he'.trans he, Nat.le_trans hdx hxy⟩

variable {original pool waits : List P} {checks : List (List P)}

private theorem feasible_sound (hm : waits ∈ h.feasible original pool checks) :
    h.Valid original pool checks waits ∧ waits.length ≤ 2 := by
  obtain ⟨hc, ht⟩ := List.mem_filter.mp hm
  obtain ⟨sub, bound⟩ := h.candidate_bounds hc
  obtain ⟨hw, ha⟩ := Bool.and_eq_true_iff.mp ht
  exact ⟨⟨fun _ hx => (List.mem_filter.mp (sub hx)).1,
          h.equivalent_iff.mpr ⟨List.all_eq_true.mp hw, fun _ hx => (List.mem_filter.mp (sub hx)).2⟩,
          h.admits_iff.mp ha⟩, bound⟩

/-- Every valid list has an equally short or shorter representative among the four. -/
theorem four_suffice (hv : h.Valid original pool checks waits) :
    ∃ c ∈ h.feasible original pool checks, c.length ≤ waits.length := by
  obtain ⟨sub, he, ha⟩ := hv
  obtain ⟨hw, ho⟩ := h.equivalent_iff.mp he
  have hs : waits ⊆ h.eligible original pool :=
    fun x hx => List.mem_filter.mpr ⟨sub hx, ho x hx⟩
  obtain ⟨c, hc, rep, len⟩ := h.compress hs
  exact ⟨c, List.mem_filter.mpr ⟨hc, Bool.and_eq_true_iff.mpr
    ⟨List.all_eq_true.mpr (fun x hx => h.replace_forced rep (hw x hx)),
     h.admits_iff.mpr (h.replace_accepts rep ha)⟩⟩, len⟩

/-- Optimality is against every list drawn from the pool, including repetitions. -/
theorem minimum (result : h.minimize original pool checks = some waits) :
    h.Valid original pool checks waits ∧ waits.length ≤ 2 ∧
    ∀ other, h.Valid original pool checks other → waits.length ≤ other.length := by
  obtain ⟨hv, hb⟩ := h.feasible_sound (List.minOn?_mem result)
  refine ⟨hv, hb, ?_⟩
  intro other valid
  obtain ⟨c, hc, len⟩ := h.four_suffice valid
  unfold minimize at result
  rw [List.minOn?_eq_some_minOn (List.ne_nil_of_mem hc)] at result
  cases result
  exact Nat.le_trans (List.apply_minOn_le_of_mem hc) len

theorem impossible_iff :
    h.minimize original pool checks = none ↔ ¬ ∃ ws, h.Valid original pool checks ws := by
  constructor
  · rintro hn ⟨ws, hv⟩
    obtain ⟨c, hc, _⟩ := h.four_suffice hv
    have hs : (h.minimize original pool checks).isSome :=
      List.isSome_minOn?_of_mem hc
    simp [hn] at hs
  · intro hn
    cases he : h.minimize original pool checks with
    | none => rfl
    | some ws => exact (hn ⟨ws, (h.minimum he).1⟩).elim

end History
end Rhi
