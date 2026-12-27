# Releasing

A version is a section of [CHANGELOG.md](../CHANGELOG.md) (`## 0.4.0 (2026-12-23)`), an annotated tag (`v0.4.0`) and a
GitHub release whose text is that section. Two scripts do the local part; pushing stays a manual step.

- `tools/release-notes.sh 0.4.0` prints the section (the release's text).
- `tools/release.sh 0.4.0 [commit]` checks that the section has its date (not "unreleased"), tags HEAD (or the commit
  given) unless the tag exists already - a published tag is never moved - writes the notes to
  `build/release-notes-v0.4.0.md` and prints the commands to push the branch and the tag and to create the release
  with `gh` (the newest version in the changelog is marked as the latest release). Tagging HEAD needs a committed tree.

Two branches: `0.4` is what people get with `git clone` and only moves with a release; `git` holds the work in progress, whose
changelog section says "(unreleased)". A release is made on `git`, and `0.4` is then moved forward to it
(`git push origin git git:0.4`, never forced). A fix made on `0.4` in the meantime is merged into `git` first.

The steps:

1. Give the section its date in `CHANGELOG.md` and commit everything.
2. `tools/release.sh X.Y.Z`
3. Run the commands it printed: `git push origin git git:0.4`, `git push origin vX.Y.Z`, `gh release create ...`.

A fix after a tag goes to a point release (`0.3.1`), not into the tag: `tools/release.sh 0.3.1 <commit>`.
