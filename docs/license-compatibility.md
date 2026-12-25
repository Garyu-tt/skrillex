# Exoboot compatibility licensing transition

Target for Skrillex-owned code: GPL-2.0-or-later. The project owner
requested alignment on 2026-12-06. Existing GPL-3.0-or-later grants
remain intact. Hekate/Exoboot upstream notices must not be rewritten.

This change stages the GPLv2 text and an audit tool. It **does not**
change the license of any existing source file or authorize linking
GPLv3-only components with GPLv2-only components. Repository admin
permissions and git author identities do not prove copyright ownership.

## Required migration evidence

1. Inventory the exact integration revision using
   `python3 tools/license_audit.py > license-audit.json`. Use a full Git
   clone; the tool refuses shallow history rather than silently omitting authors.
2. Review provenance of every required source/header, generated source,
   build input, vendored code, embedded asset and dependency. Check
   copyright notices, file history, imported code and applicable grants.
3. Obtain and record permission from each necessary rights holder, or
   evidence of an existing GPLv2-compatible grant. For original code
   owned by the project owner, the owner's instruction establishes the
   requested direction; the file inventory must still establish scope.
4. In a separate reviewed PR change only cleared files' SPDX identifier
   to GPL-2.0-or-later; retain notices and both GPL texts. Preserve
   existing permissive licenses and isolate any uncleared GPLv3 code.
5. Build and test the exact GPLv2-compatible closure. Record the source
   revision, build inputs and license inventory with each release.
   Do not link an uncleared dependency or claim repository-wide
   compatibility merely because the top-level license changed.

The default branch and the separate handoff-receiver branch also need
independent scope/provenance review before applying a transition.
Until cleared, use independent executables exchanging a documented
interoperability format where legally appropriate, not a shared
address-space link as a purported license workaround.

References:
- https://www.gnu.org/licenses/gpl-faq.html#v2v3Compatibility
- https://www.gnu.org/licenses/gpl-faq.html#WhoHasThePower
- https://www.gnu.org/licenses/license-compatibility.html
