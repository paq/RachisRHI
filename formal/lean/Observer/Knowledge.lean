import Observer.Limit

/-!
# 有限の証拠で確かめられる命題

上限の値を知らない局員を考える。候補 H には街に関する予備知識を入れてよい。
証拠には、その日記と同じ有限部分を持つ全ての続きで、命題が真であることを求める。
-/

namespace Observer.Post

variable {E : Type} {fin : Small E} {p q : World E}
  {H F : Hypotheses E} {d e : Diary E} {s t : Nat}

theorem realizable (fin : Small E) (p : World E) : ∃ d, Uniform fin p (roundBook d) :=
  ⟨fun i x => earliest fin p (hold x (i+1)), 0, fun _ => Prompt.bounded (fun _ => rfl) _⟩

theorem Through.weaken (ok : Through fin p d t) (sub : Inside q p) :
    Through fin q d t := through_iff.mpr (replay fin sub (through_iff.mp ok))

theorem SamePrefix.swap {D : Type} {d e : Nat → D} (h : SamePrefix d e t) :
    SamePrefix e d t :=
  fun i hi => (h i hi).symm

theorem SamePrefix.shorten {D : Type} {d e : Nat → D} (h : SamePrefix d e t) (le : s ≤ t) :
    SamePrefix d e s :=
  fun i hi => h i (Nat.le_trans hi le)

theorem Through.transfer (ok : Through fin p d t) (same : SamePrefix d e t) :
    Through fin p e t := by
  obtain ⟨a, h, eq⟩ := extend_prefix.mp ok
  exact extend_prefix.mpr ⟨a, h, fun i hi => (same i hi).symm.trans (eq i hi)⟩

theorem Through.shorten (ok : Through fin p d t) (le : s ≤ t) : Through fin p d s := by
  obtain ⟨a, h, eq⟩ := extend_prefix.mp ok
  exact extend_prefix.mpr ⟨a, h, eq.shorten le⟩

def Evidence (fin : Small E) (H F : Hypotheses E) (d : Diary E) (t : Nat) :=
  ∀ p, H p → Through fin p d t → F p

/-- 「はい」と言えるところまで、真の場合には必ず有限時間でたどり着く。 -/
def Verifiable (fin : Small E) (H F : Hypotheses E) :=
  ∀ p, H p → F p → ∀ d, Uniform fin p (roundBook d) → ∃ t, Evidence fin H F d t

def Downward (H F : Hypotheses E) :=
  ∀ ⦃p q : World E⦄, H p → H q → Inside q p → F p → F q

/-- 一つの日記についても、有限段階で断言できる内容がちょうど分かる。 -/
theorem evidence_iff (ok : Uniform fin p (roundBook d)) :
    (∃ t, Evidence fin H F d t) ↔ ∀ q, H q → Inside q p → F q := by
  constructor
  · rintro ⟨t, cert⟩ q hq qp
    exact cert q hq ((restrict ok t).weaken qp)
  · intro h
    obtain ⟨t, stable⟩ := stable_candidates ok
    exact ⟨t, fun q hq cand => h q hq ((stable t (Nat.le_refl _) q).mp cand)⟩

/-- 有限の証拠で確かめられる命題は、許された範囲で依存を消しても真な命題ちょうど全部。 -/
theorem verifiable_iff : Verifiable fin H F ↔ Downward H F := by
  constructor
  · intro verify p q hp hq qp fp
    obtain ⟨d, ok⟩ := realizable fin p
    exact (evidence_iff ok).mp (verify p hp fp d ok) q hq qp
  · exact fun down p hp fp _ ok => (evidence_iff ok).mpr (fun _ hq qp => down hp hq qp fp)

/-- 全ての街を候補とすると、肯定・否定をともに有限の証拠で確かめられる問いは定数。 -/
theorem decidable_iff_constant :
    (Verifiable fin (fun _ => True) F ∧ Verifiable fin (fun _ => True) (fun p => ¬F p)) ↔
      ∀ p, F p ↔ F (free E) := by
  rw [verifiable_iff, verifiable_iff]
  constructor
  · rintro ⟨yes, no⟩ p
    have sub : Inside (free E) p := fun x _ e => (show x = _ from e) ▸ p.refl x
    exact ⟨yes trivial trivial sub, fun h => Classical.byContradiction fun hn =>
      no trivial trivial sub hn h⟩
  · intro same
    exact ⟨fun p q _ _ _ => ((same p).trans (same q).symm).mp,
      fun p q _ _ _ h hq => h (((same q).trans (same p).symm).mp hq)⟩

end Observer.Post
