---
name: feedback-codex-sandbox-acl
description: "Files Codex creates in a worktree's build/ have a sandbox ACL the user account can't read; verify Codex builds on master, not in the worktree"
metadata:
  node_type: memory
  type: feedback
  originSessionId: 021cb8e9-b58e-4f89-ab8d-fe3fff0ecb79
  modified: 2026-11-27T17:13:58.182Z
---

Codex's Windows sandbox writes build outputs (for example `build/assets-short.bin` in `spi_screen-wt/<ID>`) with an ACL that the normal user account can't read. `Get-Acl` throws "unauthorized" and Python gets PermissionError. Seen in BLD1, 2026-11-27.

**Why:** my signed-build verification in the BLD1 worktree failed before compiling anything.
**How to apply:** commit Codex's work on `codex/<ID>`, merge to master, then run builds and checks on master (or point the build at a fresh dir). Don't try to fix the ACLs. Related: [[feedback-codex-workflow]].
