# Local Runtime Assets

This repository should track source code, build scripts, config templates, docs,
and small required project assets. It should not track local runtime payloads or
generated diagnosis logs.

## Local AI Runtime Payloads

Keep CUDA / ONNX Runtime GPU payloads on the local machine, outside Git history.
The current local runtime location is:

- `QtScrcpy/QtScrcpy/third_party/onnxruntime-cuda/1.24.4/`

The plain ONNX Runtime package cache files are also local-only:

- `QtScrcpy/QtScrcpy/third_party/onnxruntime/**/*.zip`
- `QtScrcpy/QtScrcpy/third_party/onnxruntime/**/*.nupkg`

Do not commit these files. They contain vendor runtime DLLs and package caches
that are too large for normal GitHub history. Preserve them through local
machine backups, release artifacts, Git LFS, or a documented install step if a
new machine needs them.

## Generated Logs And Reproduction Evidence

Generated probe output, bug reproduction captures, and live logs are local-only.
Examples:

- `aicontrol/live_repro_captures/`
- `aicontrol/test_runs/`
- `test_runs/`
- `tmp_*/`
- `tmp-*`
- `p0_live_watch_*/`
- `*.log`
- `*.log.err`
- `*.jsonl`

When a log is important, summarize the finding in a tracked Markdown document
and keep the raw log in a backup directory outside the repository.

## Publish Check

Before pushing a branch to GitHub, verify that no tracked blob is above the
GitHub hard limit:

```powershell
git ls-tree -r -l HEAD | ForEach-Object {
  if ($_ -match '^\d+\s+blob\s+[0-9a-f]+\s+(\d+|-)\s+(.+)$') {
    if ($Matches[1] -ne '-' -and [int64]$Matches[1] -ge 100MB) {
      '{0,10:N1} MiB  {1}' -f ([int64]$Matches[1] / 1MB), $Matches[2]
    }
  }
}
```
