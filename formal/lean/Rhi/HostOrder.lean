import Rhi.HostQueues

/-!
# ホストから見える完了を、普通の順序だけで表せる条件

G₁ → G₂ → K の形で、G₁ はフェンス付き、G₂ はフェンスなし、
K は別キューの後続点。この形が現れることと、二点の情報が
初めて組み合わさって完了が確定する場合があることは同値になる。
-/

namespace Rhi.Retirement

variable {P : Type} (m : Retirement P)

/-- 矢印は直接待機に限定しない。GPU 依存の推移的閉包で調べる。 -/
def Mixed : Prop :=
  ∃ g x y, m.guard g x ∧ ¬m.fenced x ∧ m.trace.before x y ∧
    m.trace.queue x ≠ m.trace.queue y

def Joint (a b x : P) : Prop :=
  m.proves [a,b] x ∧ ¬m.proves [a] x ∧ ¬m.proves [b] x

theorem mixed_witness (ht : m.trace.Generated) (mixed : m.Mixed) :
    ∃ a b x, m.Joint a b x := by
  obtain ⟨g, x, y, hg, bare, xy, diff⟩ := mixed
  let earlier := m.trace.points.filter (fun z => m.guard z x)
  have mem (z : P) : z ∈ earlier ↔ m.guard z x := by simp [earlier, m.trace.issued]
  have no (z : P) (hz : z ∈ y :: earlier) : ¬m.proves [z] x := by
    intro alone
    obtain ⟨⟨w, hw, xw⟩, cleared⟩ := m.proves_iff.mp alone
    have eq := List.mem_singleton.mp hw
    subst w
    rcases List.mem_cons.mp hz with rfl | old
    · obtain ⟨w, hw, gw⟩ := cleared g hg
      have eq := List.mem_singleton.mp hw
      subst w
      exact diff ((m.guard_iff.mp hg).2.1.symm.trans (m.guard_iff.mp gw).2.1)
    · have zx := (mem z).mp old
      have eq := ht.antisymm (m.guard_before zx) xw
      exact bare (eq ▸ (m.guard_iff.mp zx).1)
  have all : m.proves (y :: earlier) x := by
    refine m.proves_iff.mpr ⟨⟨y, by simp, xy⟩, ?_⟩
    intro z hz
    have f := (m.guard_iff.mp hz).1
    exact ⟨z, List.mem_cons_of_mem _ ((mem z).mpr hz), m.guard_iff.mpr ⟨f, rfl, Nat.le_refl _⟩⟩
  obtain ⟨a, ha, b, hb, pair⟩ := (m.two_suffice ht _ _).mp all
  exact ⟨a, b, x, pair, no a ha, no b hb⟩

private theorem from_same_queue (ht : m.trace.Generated) {x y : P}
    (xy : m.trace.before x y) (same : m.trace.queue x = m.trace.queue y) :
    m.proves [y] x := by
  have le : m.trace.value x ≤ m.trace.value y := by
    rcases Nat.le_total (m.trace.value x) (m.trace.value y) with le | ge
    · exact le
    · rw [ht.antisymm xy (m.trace.timeline same.symm ge)]
      exact Nat.le_refl _
  exact (m.inference ht _ _).mpr fun _ ok all => m.fifo ok same le (all y (by simp))

theorem single_witness (ht : m.trace.Generated) (simple : ¬m.Mixed)
    {xs : List P} {x : P} (seen : m.proves xs x) :
    ∃ y ∈ xs, m.proves [y] x := by
  obtain ⟨⟨y, hy, xy⟩, cleared⟩ := m.proves_iff.mp seen
  by_cases same : m.trace.queue x = m.trace.queue y
  · exact ⟨y, hy, m.from_same_queue ht xy same⟩
  by_cases f : m.fenced x
  · obtain ⟨z, hz, guard⟩ := cleared x (m.guard_iff.mpr ⟨f, rfl, Nat.le_refl _⟩)
    exact ⟨z, hz, m.from_same_queue ht (m.guard_before guard) (m.guard_iff.mp guard).2.1⟩
  · refine ⟨y, hy, m.proves_iff.mpr ⟨⟨y, by simp, xy⟩, ?_⟩⟩
    exact fun g hg => (simple ⟨g, x, y, hg, f, xy, same⟩).elim

/-- 一点から分かる全ての関係。それ自体はいつでも半順序になる。 -/
def precedes (x y : P) : Prop := m.proves [y] x

theorem partial_order (ht : m.trace.Generated) :
    (∀ x, m.precedes x x) ∧
    (∀ x y z, m.precedes x y → m.precedes y z → m.precedes x z) ∧
    (∀ x y, m.precedes x y → m.precedes y x → x = y) := by
  have sub {x y} (e : m.precedes x y) : m.trace.before x y := by
    obtain ⟨z, hz, xz⟩ := (m.proves_iff.mp e).1
    exact (List.mem_singleton.mp hz) ▸ xz
  refine ⟨fun x => m.proves_iff.mpr (m.least_all [x] x (by simp)), ?_,
    fun _ _ xy yx => ht.antisymm (sub xy) (sub yx)⟩
  intro x y z xy yz
  apply (m.inference ht _ _).mpr
  intro s ok done
  apply (m.inference ht _ _).mp xy s ok
  simpa [All] using (m.inference ht _ _).mp yz s ok done

def Represents (r : P → P → Prop) :=
  ∀ d, m.Observable d ↔ ∀ x y, r x y → d y → d x

theorem no_order (ht : m.trace.Generated) {a b x : P} (joint : m.Joint a b x) :
    ¬∃ r, m.Represents r := by
  rintro ⟨r, rep⟩
  let only := fun y => m.Complete (m.least [y])
  have fits (y : P) := (rep (only y)).mp
    ⟨_, m.least_possible ht [y], fun _ => Iff.rfl⟩
  -- どんな二項関係でも、その閉集合の和集合は再び閉集合。
  have either : m.Observable (fun z => only a z ∨ only b z) :=
    (rep _).mpr (fun u v uv h => h.imp (fits a u v uv) (fits b u v uv))
  have hit := (m.observable_iff ht _).mp either a b x
    (.inl (m.least_all [a] a (by simp))) (.inr (m.least_all [b] b (by simp))) joint.1
  exact hit.elim (fun ha => joint.2.1 (m.proves_iff.mpr ha))
    (fun hb => joint.2.2 (m.proves_iff.mpr hb))

/-- 混在パターンの有無が、順序だけで十分かどうかの正確な境界。 -/
theorem order_iff (ht : m.trace.Generated) : (∃ r, m.Represents r) ↔ ¬m.Mixed := by
  constructor
  · intro existsR mixed
    obtain ⟨a, b, x, joint⟩ := m.mixed_witness ht mixed
    exact m.no_order ht joint existsR
  · intro simple
    refine ⟨m.precedes, fun d => ⟨?_, ?_⟩⟩
    · rintro ⟨s, ok, eq⟩ x y xy dy
      have seen := (eq y).mp dy
      exact (eq x).mpr ((m.inference ht _ _).mp xy s ok (by simpa [All] using seen))
    · intro closed
      apply (m.observable_iff ht _).mpr
      intro a b x da db joint
      obtain ⟨y, hy, alone⟩ := m.single_witness ht simple joint
      apply closed x y alone
      simp only [List.mem_cons, List.not_mem_nil, or_false] at hy
      rcases hy with rfl | rfl <;> assumption

end Rhi.Retirement
