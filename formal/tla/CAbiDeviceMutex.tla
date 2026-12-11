------------------------- MODULE CAbiDeviceMutex -------------------------
EXTENDS Naturals, Sequences, FiniteSets

CONSTANT RespectQueued
Readers == {1, 2}
Threads == Readers \cup {3}
\* The two high bits are scaled down. At most two readers hold the mutex.
Exclusive == 8
Queued == 4
VARIABLES owners, fifo, expired, word, handoff
vars == <<owners, fifo, expired, word, handoff>>

Members(s) == {s[i] : i \in DOMAIN s}
OwnerBits(o) == IF 3 \in o THEN Exclusive ELSE Cardinality(o)
QueueBit(s) == IF s = <<>> THEN 0 ELSE Queued
Init == /\ owners = {} /\ fifo = <<>> /\ expired = {} /\ word = 0 /\ handoff = FALSE

Fast(t) == IF t \in Readers
           THEN word < Exclusive /\ (~RespectQueued \/ word < Queued)
           ELSE word = 0

Acquire(t) ==
    /\ t \notin owners \cup Members(fifo)
    /\ IF Fast(t)
       THEN /\ owners' = owners \cup {t}
            /\ word' = IF t \in Readers THEN word + 1 ELSE Exclusive
            /\ UNCHANGED fifo
       ELSE /\ fifo' = Append(fifo, t)
            /\ word' = IF (word \div Queued) % 2 = 0 THEN word + Queued ELSE word
            /\ UNCHANGED owners
    /\ UNCHANGED <<expired, handoff>>

Release(t) ==
    /\ t \in owners /\ ~handoff
    /\ owners' = owners \ {t}
    /\ handoff' = (owners' = {} /\ fifo # <<>>)
    /\ word' = IF handoff' /\ t = 3 THEN Exclusive + Queued
               ELSE OwnerBits(owners') + QueueBit(fifo)
    /\ UNCHANGED <<fifo, expired>>

Expire(t) ==
    /\ t \in Members(fifo) \ expired
    /\ expired' = expired \cup {t}
    /\ UNCHANGED <<owners, fifo, word, handoff>>

Withdraw(t) ==
    /\ t \in expired
    /\ fifo' = SelectSeq(fifo, LAMBDA u : u # t)
    /\ expired' = expired \ {t}
    /\ word' = IF fifo' = <<>> /\ ~handoff THEN OwnerBits(owners) ELSE word
    /\ UNCHANGED <<owners, handoff>>

\* With queueMutex held, drop expired heads between admissions and grant
\* either one writer or the entire leading group of readers.
RECURSIVE Grant(_, _, _)
Grant(q, late, group) ==
    IF q = <<>> THEN <<group, q>>
    ELSE IF Head(q) \in late THEN Grant(Tail(q), late, group)
    ELSE IF Head(q) \in Readers THEN Grant(Tail(q), late, group \cup {Head(q)})
    ELSE IF group = {} THEN <<{Head(q)}, Tail(q)>> ELSE <<group, q>>

HandOff ==
    /\ handoff
    /\ LET g == Grant(fifo, expired, {}) IN
       /\ owners' = g[1] /\ fifo' = g[2]
       /\ expired' = expired \cap Members(fifo')
    /\ word' = OwnerBits(owners') + QueueBit(fifo')
    /\ handoff' = FALSE

Next == HandOff \/ \E t \in Threads : Acquire(t) \/ Release(t) \/ Expire(t) \/ Withdraw(t)
Spec == Init /\ [][Next]_vars

Safety ==
    /\ owners \subseteq Threads /\ (3 \in owners => owners = {3})
    /\ Members(fifo) \subseteq Threads \ owners
    /\ Cardinality(Members(fifo)) = Len(fifo)
    /\ expired \subseteq Members(fifo)
    /\ IF handoff THEN owners = {} /\ word \in {Queued, Exclusive + Queued}
       ELSE word = OwnerBits(owners) + QueueBit(fifo)

\* While a thread waits, a new owner can only come from the live FIFO prefix.
StepSafety == [][fifo # <<>> => (owners' \ owners) \subseteq
                                    Grant(fifo, expired, {})[1]]_vars
=============================================================================
