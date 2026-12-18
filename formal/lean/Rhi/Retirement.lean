import Rhi.Execution

/-!
# GPU の完了とホストが確認できる完了

Trace の各点は、一つの論理キューで発行されたタイムライン値を表す。
通常の提出と、コマンドを含まない同期用の提出を同じ列に置ける。

GPU のカウンターが進んでも、ホストでの完了確認には、そのキューの
該当区間までにある回収用フェンスの成功も必要な場合がある。
異なるキューへの GPU 待機は、この追加条件を伝えない。
-/

namespace Rhi

variable {P : Type}

/-- 一つのタイムライン点に一つの判定を対応させる。
    同じ値を共有するバッチは一つの点として扱う。 -/
structure Retirement (P : Type) where
  trace : Trace P
  fenced : P → Bool

namespace Retirement

structure State (P : Type) where
  signal : P → Prop
  cleared : P → Prop

variable (m : Retirement P)

/-- 成功した提出の一時点。回収条件の成功はタイムライン信号より遅れてよい。
    フェンスのない点の cleared は結果に使わない。 -/
def Possible (s : State P) : Prop :=
  m.trace.Reaches s.signal ∧ ∀ x, s.cleared x → s.signal x

/-- 同じ論理キューで x の完了を報告するまでに確認する追加条件。 -/
def guard (g x : P) : Bool :=
  m.fenced g && (m.trace.queue g == m.trace.queue x) &&
    decide (m.trace.value g ≤ m.trace.value x)

theorem guard_iff {g x : P} :
    m.guard g x ↔ m.fenced g ∧ m.trace.queue g = m.trace.queue x ∧
      m.trace.value g ≤ m.trace.value x := by
  simp [guard, and_assoc]

def Complete (s : State P) (x : P) : Prop :=
  s.signal x ∧ ∀ g, m.guard g x → s.cleared g

def All (s : State P) (xs : List P) := ∀ x ∈ xs, m.Complete s x

theorem guard_before {g x : P} (h : m.guard g x) : m.trace.before g x := by
  obtain ⟨_, eq, le⟩ := m.guard_iff.mp h
  exact m.trace.timeline eq le

theorem guard_mono {g x y : P} (h : m.guard g x) (eq : m.trace.queue x = m.trace.queue y)
    (le : m.trace.value x ≤ m.trace.value y) : m.guard g y := by
  obtain ⟨f, gx, k⟩ := m.guard_iff.mp h
  exact m.guard_iff.mpr ⟨f, gx.trans eq, Nat.le_trans k le⟩

theorem fifo {s : State P} (ok : m.Possible s) {x y : P}
    (eq : m.trace.queue x = m.trace.queue y) (le : m.trace.value x ≤ m.trace.value y)
    (done : m.Complete s y) : m.Complete s x :=
  ⟨ok.1.closed x y (m.trace.timeline eq le) done.1,
    fun g hg => done.2 g (m.guard_mono hg eq le)⟩

/-- xs の全てが完了と報告されるのに必要な信号とフェンスだけを成立させる。 -/
def least (xs : List P) : State P where
  signal x := ∃ y ∈ xs, m.trace.before x y
  cleared g := ∃ y ∈ xs, m.guard g y

theorem least_possible (ht : m.trace.Generated) (xs : List P) :
    m.Possible (m.least xs) := by
  constructor
  · apply (ht.reaches_iff _).mpr
    rintro x y xy ⟨z, hz, yz⟩
    exact ⟨z, hz, m.trace.trans xy yz⟩
  · rintro x ⟨y, hy, g⟩
    exact ⟨y, hy, m.guard_before g⟩

theorem least_all (xs : List P) : m.All (m.least xs) xs :=
  fun x hx => ⟨⟨x, hx, m.trace.timeline rfl (Nat.le_refl _)⟩, fun _ h => ⟨x, hx, h⟩⟩

theorem least_le {s : State P} {xs : List P} (ok : m.Possible s) (seen : m.All s xs) :
    (∀ x, (m.least xs).signal x → s.signal x) ∧
    (∀ g, (m.least xs).cleared g → s.cleared g) := by
  constructor
  · rintro x ⟨y, hy, xy⟩
    exact ok.1.closed _ _ xy (seen y hy).1
  · rintro g ⟨y, hy, gy⟩
    exact (seen y hy).2 g gy

/-- 既に確認した点だけから、x の完了を推論できるか。二つの any の証人は別でよい。 -/
def proves (xs : List P) (x : P) : Bool :=
  xs.any (m.trace.before x) && m.trace.points.all (fun g =>
    !m.guard g x || xs.any (m.guard g))

theorem proves_iff {xs : List P} {x : P} :
    m.proves xs x ↔ m.Complete (m.least xs) x := by
  simp only [proves, Bool.and_eq_true_iff, List.any_eq_true, List.all_eq_true,
    Bool.or_eq_true, Bool.not_eq_true', Complete, least]
  constructor
  · rintro ⟨sig, fences⟩
    exact ⟨sig, fun g hg => (fences g (m.trace.issued g)).resolve_left (by simp [hg])⟩
  · rintro ⟨sig, fences⟩
    refine ⟨sig, fun g _ => ?_⟩
    cases hg : m.guard g x
    · exact .inl rfl
    · exact .inr (fences g hg)

/-- 必要十分条件。失敗する場合には least xs がそのまま反例になる。 -/
theorem inference (ht : m.trace.Generated) (xs : List P) (x : P) :
    m.proves xs x ↔ ∀ s, m.Possible s → m.All s xs → m.Complete s x := by
  rw [m.proves_iff]
  constructor
  · intro done s ok seen
    obtain ⟨signal, cleared⟩ := m.least_le ok seen
    exact ⟨signal x done.1, fun g hg => cleared g (done.2 g hg)⟩
  · exact fun h => h _ (m.least_possible ht xs) (m.least_all xs)

/-!
## 二点で足りる

同じキューのフェンスは、確認した点のうちそのキューで一番遅い一点が全て引き受ける。
信号の証人と合わせても二点でよい。
-/

private theorem two_witnesses {xs : List P} {x : P} (done : m.Complete (m.least xs) x) :
    ∃ a ∈ xs, ∃ b ∈ xs, m.proves [a, b] x := by
  obtain ⟨⟨a, ha, xa⟩, cleared⟩ := done
  let localPoints := xs.filter fun y => m.trace.queue y == m.trace.queue x
  by_cases empty : localPoints = []
  · refine ⟨a, ha, a, ha, m.proves_iff.mpr ⟨⟨a, by simp, xa⟩, ?_⟩⟩
    intro g hg
    obtain ⟨y, hy, gy⟩ := cleared g hg
    have eq := (m.guard_iff.mp gy).2.1.symm.trans (m.guard_iff.mp hg).2.1
    have mem : y ∈ localPoints := List.mem_filter.mpr ⟨hy, beq_iff_eq.mpr eq⟩
    simp [empty] at mem
  · let b := localPoints.maxOn m.trace.value empty
    have hb : b ∈ localPoints := List.maxOn_mem
    obtain ⟨mem, same⟩ := List.mem_filter.mp hb
    refine ⟨a, ha, b, mem, m.proves_iff.mpr ⟨⟨a, by simp, xa⟩, ?_⟩⟩
    intro g hg
    obtain ⟨y, hy, gy⟩ := cleared g hg
    have eq := (m.guard_iff.mp gy).2.1.symm.trans (m.guard_iff.mp hg).2.1
    have here : y ∈ localPoints := List.mem_filter.mpr ⟨hy, beq_iff_eq.mpr eq⟩
    exact ⟨b, by simp, m.guard_mono gy (eq.trans (eq_of_beq same).symm)
      (List.le_apply_maxOn_of_mem here)⟩

theorem two_suffice (ht : m.trace.Generated) (xs : List P) (x : P) :
    m.proves xs x ↔ ∃ a ∈ xs, ∃ b ∈ xs, m.proves [a, b] x := by
  constructor
  · exact fun h => m.two_witnesses (m.proves_iff.mp h)
  · rintro ⟨a, ha, b, hb, h⟩
    apply (m.inference ht _ _).mpr
    intro s ok seen
    apply (m.inference ht _ _).mp h s ok
    simpa [All] using And.intro (seen a ha) (seen b hb)

/-- d は同じ論理時刻で全ての点を検査した場合に得られる結果。 -/
def Observable (d : P → Prop) :=
  ∃ s, m.Possible s ∧ ∀ x, d x ↔ m.Complete s x

/-- 全ての可能なホスト側完了集合を、二点を前提にした含意だけで特徴づける。
    a = b の場合には一点からの推論も含む。 -/
theorem observable_iff (ht : m.trace.Generated) (d : P → Prop) :
    m.Observable d ↔ ∀ a b x, d a → d b → m.proves [a,b] x → d x := by
  classical
  constructor
  · rintro ⟨s, ok, eq⟩ a b x da db h
    apply (eq x).mpr
    apply (m.inference ht _ _).mp h s ok
    simpa [All] using And.intro ((eq a).mp da) ((eq b).mp db)
  · intro rule
    let xs := m.trace.points.filter (fun x => decide (d x))
    have mem (x : P) : x ∈ xs ↔ d x := by simp [xs, m.trace.issued x]
    refine ⟨m.least xs, m.least_possible ht xs, fun x => ⟨?_, ?_⟩⟩
    · exact fun h => m.least_all xs x ((mem x).mpr h)
    · intro done
      obtain ⟨a, ha, b, hb, pair⟩ := m.two_witnesses done
      exact rule a b x ((mem a).mp ha) ((mem b).mp hb) pair

/-- 何回かに分けて得た肯定的な結果も、その後ずっと保たれるという前提の下で使える。
    pending はこの形では引き継げない。 -/
theorem accumulated (ht : m.trace.Generated) {s : State P} (ok : m.Possible s)
    {xs : List P} {x : P} (seen : ∀ y ∈ xs, ∃ earlier, m.Complete earlier y ∧
      (∀ z, earlier.signal z → s.signal z) ∧ (∀ z, earlier.cleared z → s.cleared z))
    (h : m.proves xs x) : m.Complete s x := by
  apply (m.inference ht xs x).mp h s ok
  intro y hy
  obtain ⟨_, old, signal, guard⟩ := seen y hy
  exact ⟨signal y old.1, fun g hg => guard g (old.2 g hg)⟩

end Retirement
end Rhi
