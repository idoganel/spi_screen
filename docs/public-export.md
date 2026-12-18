# Publishing a fresh public snapshot

Run from the private checkout with Python 3.14 and Git. Replace the example
holder with the name that should appear in the public MIT licence.

```powershell
python -B tools/export_public.py --dest build/public-export --copyright "Your public name"
python -B tools/export_public.py --check build/public-export
```

The exporter pins `HEAD`, selects tracked paths from its tree and reads their
blobs directly. Commit intended source changes first. `--allow-dirty` still
exports the committed snapshot. The exporter itself, its policy and its two
templates run from this checkout. The summary lists omissions outside the
deny list and rewrite counts by file and rule.

Use a new or empty folder. `--clean` deletes **everything** in a previous
marked export, including local edits. Never use it on a folder you want to
keep. It refuses tracked trees, redirected paths, Git metadata and credential
directories. A marker permits cleanup after failure and does not certify
success. Publish only after a zero exit and a fresh standalone check.

## Contents and policy

- Include code, build scripts, host tools, tests, selected engineering docs
  with linked images and vendored LVGL. The hard path bans take priority,
  even for LVGL's `examples/libs/ffmpeg/birds.mp4`.
- Replace the private README. Leave out planning, troubleshooting and lab
  records, private workflows, unlinked pictures, local media, binary packs,
  credentials, keys, build products and all history. Only EXP1's private
  exporter, templates, rules, test and CTest entry are withheld from the
  development tools and tests.
- `tools/export_public.py` enforces path bans before reading blobs or
  descending into folders. `tools/export_public_rules.py` holds the
  allowlist, ordered substitutions and leak patterns. Prefer removing a
  private reference to making an exception. For a verified false positive,
  add the exact relative file and the shortest distinctive literal starting
  at the match to `ALLOWANCES`. Include a reason. Preserve upstream credits.
  `BINARY_HASHES` pins reviewed upstream assets with accidental byte matches
  by path and SHA-256. Reinspect changed bytes before updating a digest.
- Run `ctest --test-dir build/host -C Debug -R export_public --output-on-failure`
  after changing the policy. Any unexpected finding needs review.

## Before pushing

1. Read the public README and LICENSE. Check the year and public holder.
2. Review the file list including hidden paths, all rewrites, fixtures,
   image metadata, embedded demo keys and third-party notices. Search for
   the owner's full name, usernames, addresses, probe IDs and network names.
   A pattern scan cannot detect every private detail.
3. Verify a separate export with `scripts/check.ps1` and
   `scripts/build-fw.ps1 -Unsigned`. Build output contains local paths.
   Keep the publication tree untouched and run `--check` on it again.
4. Start a new Git repository in the clean folder outside the private
   checkout. Review the staged files before the first commit. The marker is
   ignored. Never push the private repository or reuse its Git metadata.
