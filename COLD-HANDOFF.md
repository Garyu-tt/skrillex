# Skrillex cold-start diagnostic handoff

Do not use #1431 to re-debug the known VERW/LTR issue. This archive preserves
the exact corrected source history, the cold-lineage receipts, and the
uninterrupted replay script. This PR is a diagnostic handoff, not a merge to main.

```sh
cat evidence/cold-handoff/bundle.b64.* | base64 -d > skrillex-cold-handoff.bundle
echo 'c3f4b3b4768123634afcae0b3920801eaab4e0940cee55a81d60a7bcc4339962  skrillex-cold-handoff.bundle' | sha256sum -c -
git clone -b mirbi/ubuntu-init-cold-followup skrillex-cold-handoff.bundle skrillex-cold
git -C skrillex-cold rev-parse HEAD
```

Expected source: `5e6575b6ed49e1b68f4b77ad9070331f9bd7ba94`.
Follow `skrillex-cold/COLD-HANDOFF.md`. The exact synthetic initramfs is
included; the Ubuntu kernel and private snapshots are not in GitHub.

The staged host lineage reached /init. The separate uninterrupted runner is
provided for verification, not asserted to pass. Physical Switch is not covered.
