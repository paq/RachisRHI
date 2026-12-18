import Rhi.Reports
import Rhi.Schedule

/-!
# ホストで観測できる完了集合から GPU の依存を復元できるか

成功した発行点の集合、キュー、値、フェンスの位置をそろえ、待機だけが違う
二つの履歴を比べる。ある一回の測定でなく、各履歴で可能な全スナップショットを扱う。
-/

namespace Rhi.Retirement

variable {P : Type} {m n : Retirement P} {x y : P} {xs : List P}

def SameReports (m n : Retirement P) := ∀ d, m.Observable d ↔ n.Observable d

private theorem SameReports.transfer (same : SameReports m n) (hm : m.trace.Generated)
    (hn : n.trace.Generated) (h : m.proves xs x) : n.proves xs x := by
  apply (n.inference hn xs x).mpr
  intro s ok seen
  obtain ⟨u, valid, eq⟩ := (same (n.Complete s)).mpr ⟨s, ok, fun _ => Iff.rfl⟩
  apply (eq x).mpr
  exact (m.inference hm _ _).mp h u valid (fun y hy => (eq y).mp (seen y hy))

/-- 二件の完了の後に一点の保留を置く。その三件が矛盾するかどうかで
    二点からの全ての含意が分かる。同じ点を二度調べる場合も含む。 -/
theorem same_three_iff (hm : m.trace.Generated) (hn : n.trace.Generated) :
    m.SameReports n ↔ ∀ a b x,
      m.Consistent [.complete b, .complete a, .pending x] ↔
      n.Consistent [.complete b, .complete a, .pending x] := by
  simp only [← m.accepts_iff hm, ← n.accepts_iff hn, acceptsLog, checkFrom,
    Bool.and_true]
  constructor
  · intro same a b z
    have back : n.SameReports m := fun d => (same d).symm
    have equiv : m.proves [a,b] z = n.proves [a,b] z :=
      Bool.eq_iff_iff.mpr ⟨same.transfer hm hn, back.transfer hn hm⟩
    rw [equiv]
  · intro triples d
    have eq (a b z : P) : m.proves [a,b] z = n.proves [a,b] z :=
      Bool.not_inj (Bool.eq_iff_iff.mpr (triples a b z))
    simp only [m.observable_iff hm, n.observable_iff hn, eq]

/-- 長い記録を全て比較しても、一時点で可能な完了集合の全体と同じ識別力になる。 -/
theorem same_logs_iff (hm : m.trace.Generated) (hn : n.trace.Generated) :
    (∀ rs, m.Consistent rs ↔ n.Consistent rs) ↔ m.SameReports n := by
  refine ⟨fun same => (same_three_iff hm hn).mpr (fun _ _ _ => same _), ?_⟩
  intro same rs
  have back : n.SameReports m := fun d => (same d).symm
  have eq (a b z : P) : m.proves [a,b] z ↔ n.proves [a,b] z :=
    ⟨same.transfer hm hn, back.transfer hn hm⟩
  classical
  apply Decidable.not_iff_not.mp
  simp only [m.inconsistent_iff hm, n.inconsistent_iff hn, eq]

/-- x 自身にフェンスがあれば、必要なフェンスを確認するだけで
    x の GPU 信号も必ず確認できる。 -/
theorem split_evidence :
    m.proves xs x ↔
      (¬m.fenced x → ∃ y ∈ xs, m.trace.before x y) ∧
      ∀ g, m.guard g x → ∃ y ∈ xs, m.guard g y := by
  rw [m.proves_iff]
  constructor
  · exact fun h => ⟨fun _ => h.1, h.2⟩
  · rintro ⟨signal, guards⟩
    refine ⟨?_, guards⟩
    by_cases f : m.fenced x
    · obtain ⟨y, hy, gy⟩ := guards x (m.guard_iff.mpr ⟨f, rfl, Nat.le_refl _⟩)
      exact ⟨y, hy, m.guard_before gy⟩
    · exact signal f

/-- x がフェンスなしなら、y に x より前の回収条件を全部足す。
    それらは x の信号を保証しないので、y の効き目だけを調べられる。 -/
private theorem probe (hm : m.trace.Generated) (bare : ¬m.fenced x)
    (guards : ∀ g, g ∈ xs ↔ m.guard g x) :
    m.proves (y :: xs) x ↔ m.trace.before x y := by
  constructor
  · intro h
    obtain ⟨z, hz, xz⟩ := (m.proves_iff.mp h).1
    rcases List.mem_cons.mp hz with rfl | here
    · exact xz
    · have zx := (guards z).mp here
      have eq := hm.antisymm (m.guard_before zx) xz
      exact (bare (eq ▸ (m.guard_iff.mp zx).1)).elim
  · intro xy
    refine m.proves_iff.mpr ⟨⟨y, by simp, xy⟩, fun g hg => ?_⟩
    exact ⟨g, List.mem_cons_of_mem _ ((guards g).mpr hg),
      m.guard_iff.mpr ⟨(m.guard_iff.mp hg).1, rfl, Nat.le_refl _⟩⟩

/-- 全ての可能なホスト完了集合を保存するための必要十分条件。
    検査できるのは、フェンスのない点を始点とする GPU の到達関係ちょうど全部。
    終点にフェンスがあるかどうかは問わない。 -/
theorem same_reports_iff (hm : m.trace.Generated) (hn : n.trace.Generated)
    (queues : m.trace.queue = n.trace.queue) (values : m.trace.value = n.trace.value)
    (fences : m.fenced = n.fenced) :
    m.SameReports n ↔ ∀ x y, ¬m.fenced x → (m.trace.before x y ↔ n.trace.before x y) := by
  have agree (g x : P) : m.guard g x = n.guard g x := by simp [guard, queues, values, fences]
  constructor
  · intro same a b bare
    let gs := m.trace.points.filter (fun g => m.guard g a)
    have gm (g) : g ∈ gs ↔ m.guard g a := by simp [gs, m.trace.issued]
    have gn (g) : g ∈ gs ↔ n.guard g a := by rw [gm, agree]
    have bare' : ¬n.fenced a := by rwa [← fences]
    rw [← probe (y := b) hm bare gm, ← probe (y := b) hn bare' gn]
    have swap : n.SameReports m := fun d => (same d).symm
    exact ⟨same.transfer hm hn, swap.transfer hn hm⟩
  · intro equal
    have same (ys : List P) (a : P) : m.proves ys a ↔ n.proves ys a := by
      rw [split_evidence, split_evidence]
      simp only [agree, ← fences]
      refine and_congr_left' ⟨?_, ?_⟩
      · intro h bare
        obtain ⟨b, hb, ab⟩ := h bare
        exact ⟨b, hb, (equal a b bare).mp ab⟩
      · intro h bare
        obtain ⟨b, hb, ab⟩ := h bare
        exact ⟨b, hb, (equal a b bare).mpr ab⟩
    intro d
    simp only [m.observable_iff hm, n.observable_iff hn, same]

/-- 前章の最適化が保存する GPU の全完了集合は、同じフェンス配置の下で
    ホストの全完了集合も保存する。 -/
theorem of_same_cuts (hm : m.trace.Generated) (hn : n.trace.Generated)
    (queues : m.trace.queue = n.trace.queue) (values : m.trace.value = n.trace.value)
    (fences : m.fenced = n.fenced) (same : m.trace.SameCuts n.trace) :
    m.SameReports n :=
  (same_reports_iff hm hn queues values fences).mpr (fun _ _ _ => by rw [same.order])

theorem without_fences {t u : Trace P} (ht : t.Generated) (hu : u.Generated)
    (queues : t.queue = u.queue) (values : t.value = u.value) :
    (Retirement.mk t (fun _ => false)).SameReports ⟨u, fun _ => false⟩ ↔ t.SameCuts u := by
  rw [same_reports_iff (m := ⟨t, fun _ => false⟩) (n := ⟨u, fun _ => false⟩)
    ht hu queues values rfl]
  constructor
  · intro edges d
    exact ⟨fun h x y xy => h x y ((edges x y (by simp)).mpr xy),
      fun h x y xy => h x y ((edges x y (by simp)).mp xy)⟩
  · intro same x y _
    change t.before x y ↔ u.before x y
    rw [same.order]

theorem all_fenced {t u : Trace P} (ht : t.Generated) (hu : u.Generated)
    (queues : t.queue = u.queue) (values : t.value = u.value) :
    (Retirement.mk t (fun _ => true)).SameReports ⟨u, fun _ => true⟩ :=
  (same_reports_iff (m := ⟨t, fun _ => true⟩) (n := ⟨u, fun _ => true⟩)
    ht hu queues values rfl).mpr (fun _ _ h => (h rfl).elim)

end Rhi.Retirement

namespace Rhi.Schedule

/-- 待機を置換した履歴の各接頭辞に適用できる。 -/
theorem Matches.host {P : Type} {s : Schedule P} {t u : Trace P} {p : Plan P}
    (ok : s.Matches t u p) (ht : t.Generated) (hu : u.Generated)
    (queues : t.queue = u.queue) (values : t.value = u.value) (fences : P → Bool) :
    (Retirement.mk t fences).SameReports ⟨u, fences⟩ :=
  Retirement.of_same_cuts ht hu queues values rfl ok.same_prefix

end Rhi.Schedule
