import Rhi.Progress
import Rhi.Reports
import Rhi.Visibility

/-!
# Graphics の回収と Compute の完了

G₁ は通常の提出。G₂ は G₁ を待つ同期用の提出で、独自の回収用フェンスがない。
K は G₂ を待つ Compute 提出。Vulkan のキューマネージャーを使うテストと対応する。
-/

namespace Rhi.RetirementExample

abbrev Point := Option (Option (Option Empty))

def g1 : Point := some (some none)
def g2 : Point := some none
def k : Point := none

def chain := ((Trace.empty.submit .graphics []).submit .graphics [none]).submit .compute [none]

def withFences : Retirement Point := ⟨chain, fun x => decide (x ≠ g2)⟩
def signalOnly : Retirement Point := ⟨chain, fun _ => false⟩

theorem generated : chain.Generated :=
  .submit (.submit (.submit .empty .graphics []) .graphics [none]) .compute [none]

/-- 同じ三点でも、順序が違うと整合性が変わる。三件のうちどの二件でも単独では整合する。 -/
theorem three_necessary :
    ¬withFences.Consistent [.complete g1, .complete k, .pending g2] ∧
    withFences.Consistent [.complete g1, .complete k] ∧
    withFences.Consistent [.complete g1, .pending g2] ∧
    withFences.Consistent [.complete k, .pending g2] ∧
    withFences.Consistent [.complete g1, .pending g2, .complete k] := by
  simp only [← withFences.accepts_iff generated]
  decide

/-- フェンスがなければ二件で既に矛盾する。 -/
theorem signal_conflict : ¬signalOnly.Consistent [.complete k, .pending g2] := by
  rw [← signalOnly.accepts_iff generated]
  decide

theorem joint : withFences.Joint g1 k g2 := by
  unfold Retirement.Joint
  decide

theorem cannot_use_order : ¬∃ r, withFences.Represents r :=
  withFences.no_order generated joint

/-- 三点の場合に可能な完了集合を、二つの条件だけで書き下す。 -/
theorem configurations (d : Point → Prop) :
    withFences.Observable d ↔ (d g2 → d g1) ∧ (d g1 → d k → d g2) := by
  constructor
  · intro seen
    have rule := (withFences.observable_iff generated d).mp seen
    exact ⟨fun b => rule g2 g2 g1 b b (by decide), fun a c => rule g1 k g2 a c joint.1⟩
  · rintro ⟨first, both⟩
    let s : Retirement.State Point :=
      { signal := fun z => if z = k then d k else if z = g2 then d g2 ∨ d k else d g1 ∨ d k
        cleared := fun z => d z }
    have cases3 (x : Point) : x = g1 ∨ x = g2 ∨ x = k := by
      match x with
      | none => exact .inr (.inr rfl)
      | some none => exact .inr (.inl rfl)
      | some (some none) => exact .inl rfl
      | some (some (some a)) => exact nomatch a
    have sig1 : s.signal g1 ↔ d g1 ∨ d k := by simp [s, g1, g2, k]
    have sig2 : s.signal g2 ↔ d g2 ∨ d k := by simp [s, g2, k]
    have sigK : s.signal k ↔ d k := by simp [s]
    have raw : chain.Closed s.signal := by
      intro x y xy
      rcases cases3 x with rfl | rfl | rfl <;> rcases cases3 y with rfl | rfl | rfl <;>
        first | exact fun h => h | contradiction | skip
      · exact fun h => sig1.mpr ((sig2.mp h).imp_left first)
      · exact fun h => sig1.mpr (.inr (sigK.mp h))
      · exact fun h => sig2.mpr (.inr (sigK.mp h))
    have ok : withFences.Possible s := by
      refine ⟨(generated.reaches_iff _).mpr raw, ?_⟩
      intro x hx
      rcases cases3 x with rfl | rfl | rfl
      · exact sig1.mpr (.inl hx)
      · exact sig2.mpr (.inl hx)
      · exact sigK.mpr hx
    refine ⟨s, ok, fun x => ⟨?_, ?_⟩⟩
    · intro dx
      refine ⟨ok.2 x dx, fun g hg => ?_⟩
      change d g
      rcases cases3 x with rfl | rfl | rfl <;> rcases cases3 g with rfl | rfl | rfl <;>
        first | exact dx | exact first dx | contradiction
    · intro done
      rcases cases3 x with rfl | rfl | rfl
      · exact done.2 g1 (by decide)
      · exact (sig2.mp done.1).elim id (both (done.2 g1 (by decide)))
      · exact sigK.mp done.1

/-- 確認する点は同じでも、フェンスの有無によって必要なキュー数が変わる。 -/
theorem counts :
    signalOnly.checklist [g1, k] = [(.compute, 1)] ∧
    withFences.checklist [g1, k] = [(.graphics, 1), (.compute, 1)] ∧
    withFences.checklist [g2, k] = [(.graphics, 1), (.compute, 1)] ∧
    withFences.checklist [g1, g2, k] = [(.graphics, 1), (.compute, 1)] := by decide

/-- G₂ と K が対象でも Graphics の閾値は 1 と 2 のどちらを選んでもよい。 -/
theorem limits (f : Queue → Nat) :
    withFences.Exact [g2, k] f ↔
      (f .graphics = 1 ∨ f .graphics = 2) ∧ f .compute = 1 ∧ f .copy = 0 := by
  rw [withFences.exact_iff generated]
  have casesQ (p : Queue → Prop) : (∀ q, p q) ↔ p .graphics ∧ p .compute ∧ p .copy :=
    ⟨fun h => ⟨h _, h _, h _⟩, fun h q => by cases q <;> simp [h]⟩
  rw [casesQ]
  change (1 ≤ f .graphics ∧ f .graphics ≤ 2) ∧
    (1 ≤ f .compute ∧ f .compute ≤ 1) ∧ (0 ≤ f .copy ∧ f .copy ≤ 0) ↔ _
  omega

/-- 先に G₁ だけが完了した時点で Graphics を読み、全点が完了した後で Compute を読む。
    得られる (1, 1) は同一時点ではあり得ないが、下限の閾値なら成功を返せる。 -/
def samples : Queue → Nat
  | .graphics => 1
  | .compute => 1
  | .copy => 0

theorem separated_reads :
    let a := withFences.least [g1]
    let b := withFences.least [g1, k]
    withFences.Possible a ∧ withFences.Possible b ∧
    (∀ q, withFences.reading a q ≤ samples q ∧ samples q ≤ withFences.reading b q) ∧
    withFences.reading a .graphics = samples .graphics ∧
    withFences.reading b .compute = samples .compute ∧
    ¬∃ s, withFences.Possible s ∧ withFences.reading s = samples := by
  refine ⟨withFences.least_possible generated _, withFences.least_possible generated _,
    ?_, ?_, ?_, ?_⟩
  · intro q
    rw [← withFences.upper_eq, ← withFences.upper_eq]
    cases q <;> decide
  · rw [← withFences.upper_eq]
    decide
  · rw [← withFences.upper_eq]
    decide
  · rintro ⟨s, ok, eq⟩
    have h (x : Point) := withFences.at_least generated ok x
    rw [eq] at h
    have all : withFences.All s [g1,k] := by
      simp only [Retirement.All, List.mem_cons, List.not_mem_nil, or_false, forall_eq_or_imp,
        forall_eq]
      exact ⟨(h g1).mp (by decide), (h k).mp (by decide)⟩
    have implied := (withFences.inference generated _ _).mp joint.1 s ok all
    exact (show ¬chain.value g2 ≤ samples (chain.queue g2) by decide) ((h g2).mpr implied)

/-- 同一時点では等価な二つの閾値が、時間をまたぐ読み出しでは異なる答えを出す。
    1 なら最初の照会で打ち切らず、K から G₂ の信号を確認できる。 -/
theorem earlier_success :
    (withFences.compile [g2, k]).result samples = true ∧
    (Poll.test [(.graphics, 2), (.compute, 1)]).result samples = false := by decide

theorem two_needed (tree : Poll) (h : withFences.Correct [g1, k] tree) :
    2 ≤ (tree.path (withFences.reading (withFences.least [g1, k]))).length :=
  (withFences.optimal generated [g1,k]).2.2 tree h

/-- G₁ と K の二点がそろえば、G₂ の確認を足しても判定は変わらない。 -/
theorem omit_bridge (s : Retirement.State Point) (ok : withFences.Possible s) :
    withFences.All s [g1, g2, k] ↔ withFences.All s [g1, k] := by
  have infer := (withFences.inference generated _ _).mp joint.1 s ok
  simp only [Retirement.All, List.mem_cons, List.not_mem_nil, or_false, forall_eq_or_imp,
    forall_eq] at infer ⊢
  exact ⟨fun h => ⟨h.1, h.2.2⟩, fun h => ⟨h.1, infer h, h.2⟩⟩

/-- K の待機を落とす。同じ発行点でも GPU 上では K だけが先に終われる。 -/
def missingWait := ((Trace.empty.submit .graphics []).submit .graphics [none]).submit .compute []

theorem missing_generated : missingWait.Generated :=
  .submit (.submit (.submit .empty .graphics []) .graphics [none]) .compute []

theorem different_gpu : ¬chain.SameCuts missingWait := by
  intro same
  have edge : chain.before g2 k := by decide
  rw [same.order] at edge
  contradiction

/-- 全点に回収条件があるモデルでは、完了集合の比較だけではこの欠落を検出できない。 -/
theorem hidden_wait :
    (Retirement.mk chain (fun _ => true)).SameReports ⟨missingWait, fun _ => true⟩ ∧
      ¬chain.SameCuts missingWait :=
  ⟨Retirement.all_fenced generated missing_generated rfl rfl, different_gpu⟩

/-- G₂ に独自の回収条件がない場合には検出できる。 -/
theorem visible_wait :
    ¬withFences.SameReports ⟨missingWait, withFences.fenced⟩ := by
  intro same
  have eq := (Retirement.same_reports_iff (m := withFences)
    (n := ⟨missingWait, withFences.fenced⟩) generated missing_generated rfl rfl rfl).mp same
  have impossible := (eq g2 k (by decide)).mp (by decide)
  contradiction

open Retirement.Entry

-- 同じ値の後続エントリーに独自のフェンスがなくても、先頭の保留が効く。
example : retired 3 [⟨1,true⟩, ⟨2,false⟩, ⟨2,true⟩] = 1 := by decide
-- 最初の未完了がカウンターより先なら、そこまで進んだことにはできない。
example : retired 1 [⟨3,false⟩] = 1 := by decide
-- ソートの仮定を外すと、未完了を読み飛ばしてしまう。
example : retired 2 [⟨3,true⟩, ⟨1,false⟩] = 2 := by decide

end Rhi.RetirementExample
