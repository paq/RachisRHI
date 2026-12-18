import Rhi

/-!
# RHI数学 02　GPU の信号と CPU が確認できる完了

Graphics 上の通常の提出を G₁、その次の同期用の提出を G₂ とする。
Compute の提出 K は G₂ を待つ。GPU の信号の順序は G₁ → G₂ → K。
G₁ と K だけが、それぞれ回収用フェンスを持つ。

CPU が K の完了を確認できた。G₂ の完了も確認できるだろうか。

下の表の左は既に確認した点。右には、そこから確定するものを全部挙げた。
右にない点は未確定なので、実際にはもう終わっているかもしれない。
-/

open Rhi Rhi.RetirementExample

def label : Point → String
  | none => "K"
  | some none => "G₂"
  | some (some _) => "G₁"

def implied (xs : List Point) :=
  [g1,g2,k].filter (withFences.proves xs)

#eval do
  for xs in [[], [g1], [g2], [k], [g1,k]] do
    IO.println s!"{xs.map label}  ⇒  {(implied xs).map label}"

/-!
K が保証するのは G₂ の GPU 信号。G₁ の回収用フェンスが保留中ならば、
Graphics の完了報告は G₁ の手前で止まる。G₁ の完了も確認できれば、
この保留はなくなり、G₂ の完了が初めて確定する。

{G₁} と {K} はそれぞれあり得るのに、ちょうど {G₁,K} はあり得ない。
どんな二項関係でも、その下に閉じた二集合の和集合は再び閉じている。
したがって点を増やさずに通常の半順序で表すことはできない。
-/

#check configurations
#check cannot_use_order
#check Retirement.order_iff

/-!
## どの二件も正しいのに、三件そろうと矛盾する

G₁ の完了、K の完了、G₂ の保留をこの順で観測したとする。
G₂ の信号と G₁ のフェンスの両方がそろった後で、G₂ が保留になることはない。
保留を K の完了より前に戻せば、一貫した説明ができる。

完了報告は記憶し、保留報告のたびに以前の完了だけでその点の完了が保証されるか調べる。
この検査は必要十分。どれほど長い矛盾した記録にも、高々三件の矛盾した部分列がある。
二件ずつの検査で済む条件は、ホストの完了集合を半順序で表せる条件と一致する。
-/

#eval do
  let a := Retirement.Report.complete g1
  let b := Retirement.Report.complete k
  let c := Retirement.Report.pending g2
  for (description, rs) in [
      ("G₁ 完了 → K 完了", [a,b]),
      ("G₁ 完了 → G₂ 保留", [a,c]),
      ("K 完了 → G₂ 保留", [b,c]),
      ("G₁ 完了 → K 完了 → G₂ 保留", [a,b,c]),
      ("G₁ 完了 → G₂ 保留 → K 完了", [a,c,b])] do
    let answer := if withFences.acceptsLog rs then "整合" else "矛盾"
    IO.println s!"{description}  ⇒  {answer}"

#check three_necessary
#check signal_conflict
#check Retirement.three_reports
#check Retirement.order_iff_pairs

/-!
## 何本のキューを読めば、今すぐ回収できると分かるか

G₁ と K の両方で同じオブジェクトを使ったとする。後続の作業まで待つことなく、
対象の全点がホストで完了と報告されるかを判定したい。
調べる点を次の二種類に絞れる。

1. 他の対象のどれにも先行しない、GPU 上で極大な利用点。
2. 各対象と同じキューで、その対象までに回収用フェンスがある全ての点。

この中から各キューで一番大きい値を一つ選ぶ。該当する点のないキューは読まない。
-/

#eval do
  IO.println s!"信号のみ    {repr (signalOnly.checklist [g1,k])}"
  IO.println s!"回収条件あり {repr (withFences.checklist [g1,k])}"
  IO.println s!"対象を G₂ と K に変更 {repr (withFences.checklist [g2,k])}"

#check two_needed
#check omit_bridge

/-!
G₁ と K が対象のとき、回収用フェンスがあれば K だけでは足りない。
どんな順で照会しても、両キューを読まなければ正解できない状態がある。
目的関数は最悪の場合のキュー照会回数で、実時間や再試行回数は含まない。

## 同じ本数ならどこまでの値を要求すればよいか

今度は G₂ と K が対象。Graphics の閾値は 1 でも 2 でもよい。
1 で足りる理由は、K が G₂ の信号を保証するから。0 では G₁ のフェンスを見落とす。
一般に、上で計算した値が下限。対象が全て完了すれば必ず確認できる最大値が上限。
正確な閾値はちょうどその範囲内で、キューごとに独立に選べる。0 は照会を省く。
-/

#check Retirement.exact_iff
#check limits
#eval do
  for q in [Queue.graphics, .compute, .copy] do
    let lo := withFences.lower [g2,k] q
    let hi := withFences.upper [g2,k] q
    IO.println s!"{repr q}  {lo} ≤ 閾値 ≤ {hi}"

/-!
## 読み出しの間に GPU が進むと違いが出る

G₁ だけが完了した時に Graphics の値 1 を読み、全て完了した後に Compute の値 1 を読む。
この (1, 1) は一つの瞬間にはあり得ない。だが二番目の読み出しまでに G₂ は完了する。
Graphics に 2 を要求すると最初の読み出しで打ち切り、1 なら K まで読んで成功する。

読み出しごとに開始時と終了時の完了値の間の値が返れば、成功は終了時の完了を保証する。
失敗が示すのは開始時に未完了だったことまで。未完了の報告をいつまでも持ち越せない。
-/

#check separated_reads
#check earlier_success
#eval do
  let small := withFences.compile [g2,k]
  let large := Poll.test [(.graphics, 2), (.compute, 1)]
  for tree in [small, large] do
    IO.println s!"{repr (tree.path samples)}  ⇒  {tree.result samples}"

/-!
## バッチのどこにフェンスを置くか

Vulkan の回収ループは先頭から一件ずつ取り出す。同じ値の二件で、未成功のフェンスを
二件目だけに置くと、完了値が 0 のまま一件目の参照だけ解放される。
現行実装は先頭に置く。すると回収される列は報告済みの値までの全エントリーと一致する。
-/

#check Retirement.Entry.collected_eq
#check Retirement.Entry.late_fence
#eval do
  let head : Retirement.Entry := ⟨1,false⟩
  let other : Retirement.Entry := ⟨1,true⟩
  for es in [[head, other], [other, head]] do
    let value := Retirement.Entry.retired 1 es
    let count := (Retirement.Entry.collected 1 es).length
    IO.println s!"完了値 {value}  回収した件数 {count}"

/-!
## 待機を消した間違いを完了集合の比較で発見できるか

同じ三点のまま、K の待機を消す。GPU の完了順序は必ず変わる。
G₂ をフェンスなしとすれば可能なホストの完了集合からも違いが見える。
全点に独立に遅れ得るフェンスを置くと、違いが見えなくなる。
同じキューと値を使い、フェンス位置も固定したとき、観測で復元できる
GPU の到達関係は、フェンスのない点を始点とする部分である。

さらに、二つの履歴を区別できる記録があるなら「完了、完了、保留」の三件で区別できる。
同じ点を二度確認してもよい。比較するのは各履歴が許す記録の全体であり、一度の実行ではない。
-/

#check Retirement.same_three_iff
#check Retirement.same_logs_iff
#check hidden_wait
#check visible_wait
#check Schedule.Matches.host
#print axioms Retirement.inference
#print axioms Retirement.observable_iff
#print axioms Retirement.order_iff
#print axioms Retirement.accepts_iff
#print axioms Retirement.three_reports
#print axioms Retirement.order_iff_pairs
#print axioms Retirement.same_three_iff
#print axioms Retirement.same_logs_iff
#print axioms Retirement.Models.reading_eq
#print axioms Retirement.Entry.collected_eq
#print axioms Retirement.Models.between
#print axioms Retirement.exact_iff
#print axioms Retirement.optimal
#print axioms Retirement.during_optimal
#print axioms Retirement.same_reports_iff
#print axioms RetirementExample.configurations
