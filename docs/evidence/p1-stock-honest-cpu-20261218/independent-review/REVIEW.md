# Independent honest-CPU evidence review

The frozen packet manifest SHA256 `a5115c2b49d28123967cfe66e91f4888ffd53a25b26a20efb7d0bec346cab15d` has 151 sealed artifacts. Its recorded facts pass independent inspection. The original package was read only; no VM or device call was made for this review.

Attempt 01 has runtime exit 2, empty serial and the production disk attachment lock error. Attempt 02 has the original kernel's no-FPU requirement refusal before `/init`, external SIGTERM/exit -15, 43 periodic progress records with the last 172225876 retired/22982 calls, no final runtime statistics and no guest frame. Source and two distinct writable disk identities/hashes are consistent. The sole capture event is renderer-open.

The original incorrect count 1 remains preserved in the initial summary and original initial-derived archive. The corrected summary records zero guest frames, one capture artifact and one open event. Independent archive inventory/content/hash inspection confirms the preserved initial export, and the raw serial/runner/capture bytes are identical in both presentations.

The actual stop request, sent receipt, runner identity and all three final absent-process identities agree. Request serial/runner prefix lengths and SHA256 values match preserved prefix files, which remain exact prefixes of the final logs.

Normal and optimized verification pass. Independent fully resealed copies with guest_frame_count=1, natural-stop misclassification and invented exact-final count are rejected in both modes. These controls regenerate nested export seals and transport archives, so they reach semantic checks.

## Finding requiring a verifier follow-up

A fully resealed copy with `operator-stop-sent.json` PID changed to 1 still passes the package verifier in both modes. The original facts are correct, but the verifier checks derived stop labels without cross-checking the raw stop receipt's PID/starttime against the request, runner and final identity records. Add those checks before describing external-stop attribution as fully semantically verified. The exact independent checks and reproducer are in `check.py` and `result.json`.

The initial-derived archive is currently protected by its outer seal, while the verifier semantically checks only the first-attempt and corrected archives. The independent review covered that third archive; adding the same comparison to the verifier would make this provenance check reproducible there too.

Recommendation: keep the original experiment and correction intact, add the narrow verifier identity/provenance checks, then seal/publish. No rerun or guest change is needed.
