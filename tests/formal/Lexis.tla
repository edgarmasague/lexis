---- MODULE Lexis ----
(* Two concurrent partial reloads: A changes the locale, B the fallback.
   UseMutex = TRUE models a mutex held for the whole read-then-apply. *)
CONSTANT UseMutex
VARIABLES locale, fallback, seen, pc, lock
vars == <<locale, fallback, seen, pc, lock>>
P == {"A", "B"}

Init == /\ locale = "en"
        /\ fallback = "en"
        /\ seen = [p \in P |-> <<"en", "en">>]
        /\ pc = [p \in P |-> "read"]
        /\ lock = "free"

Read(p) == /\ pc[p] = "read"
           /\ UseMutex => lock = "free"
           /\ lock' = IF UseMutex THEN p ELSE lock
           /\ seen' = [seen EXCEPT ![p] = <<locale, fallback>>]
           /\ pc' = [pc EXCEPT ![p] = "apply"]
           /\ UNCHANGED <<locale, fallback>>

Apply(p) == /\ pc[p] = "apply"
            /\ locale' = IF p = "A" THEN "es" ELSE seen[p][1]
            /\ fallback' = IF p = "B" THEN "pt" ELSE seen[p][2]
            /\ lock' = "free"
            /\ pc' = [pc EXCEPT ![p] = "done"]
            /\ UNCHANGED seen

Done == \A p \in P : pc[p] = "done"

Next == \/ \E p \in P : Read(p) \/ Apply(p)
        \/ Done /\ UNCHANGED vars

Spec == Init /\ [][Next]_vars

NoLostUpdate == Done => (locale = "es" /\ fallback = "pt")
====
