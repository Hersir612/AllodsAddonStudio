# Running addon tests in CI

Use a runner with Bash, the editor built with `--test` support, and the same SampleCommon
directory as your addon. Set `AOUIEDITOR` to the executable path if it is outside PATH.
Set `SAMPLE_COMMON` to the SampleCommon directory on the runner.

Copy `run.sh` and the Lua files from the directory named after your project into
`tests/emulator/` in that project. Run the suite in CI using the commands below.

From the editor repository you can also run the samples against sibling checkouts.

```bash
export AOUIEDITOR="$PWD/build/aas"
bash examples/frame-tests/run.sh ../ModernUI/src/ModernUI \
    examples/frame-tests/ModernUI --common "$SAMPLE_COMMON"
# After ModernDamageMeter's normal build.sh
bash examples/frame-tests/run.sh ../ModernDamageMeter/build/ModernDamageMeter \
    examples/frame-tests/ModernDamageMeter --common "$SAMPLE_COMMON"
```

Each top-level `*.lua` in the suite starts a fresh process. The script runs every file,
returns the highest exit code and rejects an empty suite. It saves stdout under
`frame-reports/` (override with `REPORTS`). A completed run produces JSON even on an
assertion failure. Input errors can produce plain diagnostics before a run starts.
Pass shared options after the directory, for example `--fixture raid.json --ticks 120`.
Keep tests outside the addon directory and use distinct report directories for suites
with matching filenames.

See the [frame schedule and report format](../../docs/USER_GUIDE.en.md#running-from-the-command-line)
and the [standalone regression fixtures](../../tests/frame/).
