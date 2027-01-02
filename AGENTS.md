<!-- pipeline:begin -->
# 管线契约（PIPE-GOV-004）

- 规范位置：`PIPELINE_HOME` 或规范 URL（PIPE-GOV-005）
- 本仓库等级：`L1`
- `SPEC_VERSION`：`2.1.2`
- L0 入口：单张 issue 由 Owner 加 `lane/L0` 走快速直推（PIPE-L0-001～010）

## 三条红线

1. 先开 issue 再动手（PIPE-ISSUE-001）。
2. 一 issue 一 PR，且由独立 Reviewer 评审（PIPE-PR-001、PIPE-ROLE-003）。
3. 回签通过才能关单（PIPE-MERGE-005、PIPE-MERGE-006）。

## 检查命令

- `pipeline-check.ps1`
- `new-worktree.ps1`
- `prune-worktrees.ps1`
- `pipeline-audit.ps1`

规则正文见 PIPELINE.md，本块不放条文。
<!-- pipeline:end -->
