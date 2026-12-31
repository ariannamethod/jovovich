# Review every changed path

The batch path collects all changed files between two commits, evaluates each
file through the existing NoTorch + AML reviewer, and emits one complete report.
`aml/report.aml` chooses **CONCERN** if any file received CONCERN; otherwise it
chooses **CLEAN**. Each file retains its original probability pair.

Run from the JOVOVICH repository root after `make`. Check the exit status of
each command before continuing; a shell script can use `set -e`.

```sh
./build/jovovich-pack --all /path/to/repo BASE HEAD RULES.md > batch.jsonl
./build/jovovich model.gguf tokenizer.gguf --json < batch.jsonl > answers.jsonl
./build/jovovich-report batch.jsonl answers.jsonl > report.md
./build/jovovich-report batch.jsonl answers.jsonl --json > report.json
```

An optional inclusive rule range follows `RULES.md`, for example `65 67`.
The rules come from BASE for every file. Paths come from Git's NUL-delimited
changed-path list, with rename detection disabled; a rename contributes its
deleted and added paths. The model loads once for the JSONL input and starts
each file with a fresh inference cache.

Changed submodule pins are included even when the reviewed repository has
`diff.ignoreSubmodules=all` or a per-submodule ignore setting. Their patches
use the short format with full old/new commit IDs, independent of
`diff.submodule`. This captures the dependency pin change at its Git path.

## One-command PR review

`build/jovovich-review` connects the text-review stages and returns JSON. Run
from the JOVOVICH root after `make`. The checkout must contain the PR's exact
base and head commits. Supply GitHub metadata in `pr.json`, containing `number`,
`url`, `createdAt`, `baseRefOid` and `headRefOid` (for example, export those fields
with `gh pr view NUMBER --repo OWNER/REPO --json ...`). Full 40- or 64-character
commit IDs are required; branch names and abbreviated IDs are refused.

```sh
mkdir -p memory
./build/jovovich-review /path/to/repo OWNER/REPO pr.json memory output-rule \
  model.gguf tokenizer.gguf run-001 --remember RULES.md 1 3 \
  --probe src/output.c /absolute/path/to/driver 0 > review.json
```

The probe is optional and repeatable for different changed files. Each uses
the existing [counterexample driver contract](counterexamples.md) to execute
the exact base and head. Unselected files retain their packed bytes and still
receive a model review. Duplicate or absent probe paths abort the run. The
judge and signature generation run serially; signatures use the pinned original
OneJev model and apply only to rows with selected execution evidence.

For a mixed text/HTML/image PR, add the visual journal and a JSONL file of
[comparison requests](fact-memory.md#compare-a-visual-change):

```sh
./build/jovovich-review /path/to/repo OWNER/REPO pr.json memory button-rule \
  model.gguf tokenizer.gguf run-002 --remember RULES.md 1 3 \
  --with-visual visual-memory comparisons.jsonl > review.json
```

The requests select existing before/after image observations. The command
copies their exact input bytes to `run-002/visual-requests.jsonl`, then passes
the repository and PR number from its validated metadata through packing,
inference and reporting. Every changed binary image needs one comparison tied
to that path and exact commit pair. The existing
[mixed-review rules](#combine-text-and-visual-reviews) apply, including the full
committed HTML view and image-only changes. Visual observations stay unchanged;
the complete review and its predecessor are recorded in the PR journal.

`--probe` also works on text and HTML paths in a mixed PR. It verifies and
measures that text change independently, then attaches its execution trace to
the original mixed row. Reporting checks the complete manifest, HTML state and
visual receipts together. A probe targeting an image path stops the run.

Omit `--remember RULES.md 1 3` on later runs to recall `output-rule` from AML.
Every run requires a new output directory. The previous observation is selected
within the supplied repository and PR number. A new inference can add a new
dated observation even when the code is unchanged.

The directory retains `pr.json`, command arguments, `packed.jsonl`, the measured
`batch.jsonl`, original `answers.jsonl`, per-stage stderr and process exit status.
Only a completed report becomes `report.json`. On failure the command stops,
returns nonzero and preserves `.partial` output; later stages do not run. An
explicit `--remember` stores the rule during packing and survives later failures.
The report validates all answers before writing a PR observation. If the final
file or stdout write fails after the AML commit, the observation may already be
saved; retrying the same answers retains its original identity and predecessor.

Read a completed report without inference or any memory write:

```sh
./build/jovovich-review --show run-001
```

For a minimal local page, render that saved result as HTML:

```sh
./build/jovovich-review --show run-001 --html > review.html
```

Open `review.html` in a browser. The page carries its own styles and uses native
disclosures for diffs, execution evidence, probabilities and the previous review.
It needs no server, scripts, external fonts or network connection. Rendering
reads the saved files; it performs no inference and writes no journal entries.

`build/jovovich-view report.json [pr.json]` uses the same renderer for standalone
text or mixed text/image reports. Optional PR metadata must match the report's
repository and exact commit pair. The view checks its displayed summary, file
decisions, signature associations and history fields before emitting HTML.
Probability labels use one decimal place; the complete original JSON, including
full precision, timestamps and hashes, remains available under **Complete source
record**. Code, quoted rules and every other input string are rendered literally.
Visual reports show the stored before/after image observations.

If reporting failed after inference, retry that stage using the retained files:

```sh
./build/jovovich-report run-001/batch.jsonl run-001/answers.jsonl --json \
  --signature model.gguf tokenizer.gguf --memory memory \
  --record-pr OWNER/REPO run-001/pr.json --compare-previous
```

This retries signature generation, while keeping the original judge answers.
For a mixed run, also pass `--with-visual visual-memory OWNER/REPO NUMBER` to
the report command, using the original visual journal and PR scope.
The command operates locally; GitHub metadata is supplied as input and the
result is saved for the caller to publish.

### Continue an interrupted review

Run from the same JOVOVICH working directory as the original attempt:

```sh
./build/jovovich-review --resume run-001 run-001-retry > review.json
```

The destination must be new. The source attempt, including partial output and
diagnostic files, stays untouched. `resume.json` records SHA-256 checksums of
captured inputs and completed stages. Resume verifies and copies those files,
then continues the existing pipeline. Completed probes and model answers are
reused. If only reporting failed, it retries reporting with the exact saved
answers; an already committed AML observation keeps its identity. A completed
report can be copied without inference or journal writes.

The captured PR metadata, expanded command, profile and image-comparison requests
supply the resumed attempt. Their original input files may have moved or been
edited. Filesystem paths in the saved command still refer to the original
working directory. Git objects, drivers and model files are needed only by the
stages that still have to execute. The saved rule and PR continue to pass the
ordinary Git, scope and reporting checks.

An active attempt is locked, including a model or driver left running after its
parent exits. Missing, changed or symlinked checkpoint files stop resume before
any stage runs. An unsealed output from an interrupted stage is kept in the
source attempt and that stage runs again in the new one. A completed model
output rejected by reporting remains the same evidence on retry.

Resume requires the checkpoint emitted by this version. Earlier saved runs can
still be viewed, or their reporting stage retried with the explicit command above.

The opt-in historical acceptance test runs the archived Git packer repair from
[PR #46](https://github.com/ariannamethod/jovovich/pull/46) on `src/pack.c`, and the
final corrective commit from [PR #72](https://github.com/ariannamethod/jovovich/pull/72)
through the complete command. That commit changes one shell test. Exact reverse
patches supply regression controls. The test executes both historical versions,
keeps their outputs, checks the native verdicts, recalls their separate rules,
and resumes a report failure after its AML observation has committed.

Use a full clone with the native build and an explicit jq 1.8.1 executable.
Before inference, the test builds `build/batch-fixture` using the already built
native libraries; the archived shell test needs that additional executable.

```sh
python3 tests/check_repository_history.py --work /path/to/new-history-run \
  --model /path/to/jovovich.gguf --tokenizer /path/to/tokenizer.gguf \
  --jq /path/to/jq-1.8.1
```

Expected decisions, source commits and asset hashes are written before inference.
The run retains its commands, answers, reports, probe output and journals. It also
checks that PR #46's full 21-path change reports both oversized answer archives
in one pass and emits no partial answers.

### Save a repository profile

Keep the checkout, journals, weights, rule and probe drivers in an explicit
local JSON file. For example, `profiles/render.json`:

```json
{
  "schema": "jovovich.repository-profile/1",
  "repository": "studio/render",
  "checkout": "../../render",
  "memory": "../memory",
  "model": "../weights/jovovich.gguf",
  "tokenizer": "../weights/tokenizer.gguf",
  "rule": {"key": "output-rule", "path": "RULES.md", "first": 1, "last": 3},
  "probes": [{"file": "src/output.c", "driver": "../drivers/output", "mode": 0}]
}
```

Create the memory directory, then run from the JOVOVICH root:

```sh
./build/jovovich-review --profile profiles/render.json pr.json run-001 \
  --remember --probe src/output.c > review.json
./build/jovovich-review --profile profiles/render.json next-pr.json run-002 \
  --probe src/output.c > next-review.json
```

`--remember` uses the saved rule path and inclusive line range. Omit it to
recall that rule from AML. `--probe FILE` selects a configured driver and mode;
unselected drivers are not executed. Selected paths must appear in this PR.
`probes` is optional and accepts up to 64 distinct paths. To review images, add
`"visual_memory": "../visual-memory"` to the profile and pass
`--with-visual comparisons.jsonl` for that run.

### Which rule applies here?

Add an optional `scoped_rules` array to the profile. For example,

```json
"scoped_rules": [
  {"scope": "src/", "key": "source", "path": "src/RULES.md", "first": 1, "last": 3},
  {"scope": "src/output.c", "key": "output", "path": "SPEC.md", "first": 7, "last": 9}
]
```

An exact Git path wins, then the longest matching directory ending in `/`,
then the original `rule`. Paths are literal and relative to the Git root.
`src/` includes `src/lib/a.c` and leaves `src2/a.c` alone. Up to 64 unique
scopes can share keys if each key always names the same path and lines.

Every changed path gets its own selection, including both sides of a rename.
The reviewer submits one batch in Git order and produces one verdict. A single
`CONCERN` anywhere makes the PR a `CONCERN`. The HTML view shows the rule key,
source and lines beside each file when different rules apply.

With scoped rules, `--remember` reads the selected lines from the base commit.
All keys share one AML journal snapshot. A failed lookup or invalid source
during packing leaves the journal unchanged. A successful pack publishes the
rules together, before inference. Recall checks the path and line range even
if two sources have identical text. An image comparison in a multi-rule batch
must use the same rule as its selected path.

The expanded command keeps the fallback and the literal `--scoped-rules` array
for multi-rule runs. A restart uses those selectors and the captured commit
pair. The batch digest binds each file to its receipt. Text batches use
`jovovich.git-batch/3`, visual batches use `/4`. Single-rule batches retain
`/1` and `/2`. Multi-rule reports use `"rule_scope":"per_file"`. Text answers
carry their own facts and `visual_facts` lists the image receipts. History
compares rule changes per path. Use `--probe` for inline execution checks.
Standalone replay findings and snapshot routes still require one shared rule.

### Captured profile and paths

Relative filesystem paths in the profile are based on the real profile file's
directory (also when opened through a symlink). Rule and probe file paths are
Git paths, preserved literally. PR metadata, output directories and comparison
request filenames on the command line remain relative to the calling directory.
The profile is explicitly selected on each invocation; there is no config
discovery or shell expansion. Unknown fields, duplicate keys, invalid types,
duplicate probes and unknown options are refused. Profiles are limited to 64 KiB.

The existing command still validates the profile's repository against the PR
URL and exact Git commits. Different profiles can share a memory directory;
rule facts and PR history remain separated by repository. Each run captures
the exact profile bytes in `profile.json`, the original invocation in
`profile-request.json`, and the expanded ordinary command in `request.json`.
Later edits to the source profile do not change the active run or its saved view.

## Add a learned signature

For reports with verified paired execution traces, add the signature pass:

```sh
./build/jovovich-report batch.jsonl answers.jsonl \
  --signature model.gguf tokenizer.gguf > report.md
```

This uses the original pinned OneJev model and the 44 KiB of learned output
rows in `models/signature-head.f32`. It generates two forms, once per report,
from only the equal/different relation. The renderer inserts the exact observed
and required values from each selected verified run and retains its file verdict:

```text
CLEAN: "Save". As required: "Save".
CONCERN: "Delete". Expected: "Save".
```

Text retains its bytes; count and sequence traces use their existing canonical
projections. Equality selects wording, independently of the model verdict.
Rows without a selected execution receive no signature. Original answers,
probabilities and saved fact/review evidence retain their content. The learned
rows replace eleven private caption logits; the model's weights stay untouched.

With `--json`, `signatures` contains the exact values, rendered text and status;
`signature_generation` records raw forms, token IDs, stop reasons and SHA-256
identities for weights, tokenizer, rows, policy and prompts. Unsupported forms
or unfinished generation receive a marked factual fallback. Invalid assets or
an inference failure abort publication. With no selected execution, generation
is skipped and these fields are an empty array and `null`, respectively.

The flag is optional. Run the real model check with
`python3 tests/check_signature_report.py --native model.gguf tokenizer.gguf`.
`make check` covers the report binding and fallback paths with explicit fixtures.
On hosts where `/tmp` is RAM-backed, `TMPDIR` can point to trusted disk storage
for the verified model copy, as with ordinary inference.

## Complete input and output

Each packed input retains the [Git source contract](git-review.md) and adds:

| Batch field | Content |
| --- | --- |
| `schema` | `jovovich.git-batch/1` |
| `scope` | `all_changed_paths` |
| `id` | SHA-256 of the ordered file/context/source manifest |
| `index` | Zero-based position in the manifest |
| `count` | Total number of changed paths |

The digest covers the schema, scope and ordered items, each containing `file`,
the context `id`, and complete Git `source`. All rows must agree on the batch
ID, count, commit pair and selected baseline rules. The report recomputes the
digest and requires every position exactly once.

For each answer, the report verifies the corresponding file, context, excerpts,
Git metadata, pinned model and revision, weight/tokenizer hashes, exact input-row
hash, AML question, probability pair, verdict and execution timestamp. It also
checks JSON syntax and rejects duplicate keys. For adapter runs, it verifies
one readout digest across all answers and includes it in the JSON report. Missing, extra, repeated,
reordered or inconsistent answers cause a nonzero exit with no report bytes
written. A model run that stops partway leaves a partial answer stream which
the report refuses. The final report is buffered until all checks pass.

The packer accepts up to **64 changed paths**, **256 KiB per Git capture**, and
**16 MiB per batch**, with **1 MiB per JSONL row**. Report inputs and answer
streams have the same row and total byte bounds. In the text-only mode, binary changes or an exceeded
bound abort the entire pack before any row is written. The native model reads
UTF-8 that passes the NFC quick check, up to 8,192 tokens. A PR review lists a
longer text file as not reviewed, with its token count, and judges the rest. The
verdict then covers the reviewed files, and the headline and HTML view say so.

A batch that selected an AML rule fact also binds its complete receipt into the
batch digest. Every file uses that receipt and the report checks it against
each answer. Saved packs and answers carry everything needed to replay this
check. [Rule memory](fact-memory.md)

## Output

Markdown starts with the overall verdict and exact file counts, followed by the
existing English answer for every file: decision, source commits, selected rule,
patch and both probabilities. JSON uses `jovovich.review-report/1`:

| Field | Content |
| --- | --- |
| `scope` | `all_changed_paths` |
| `batch_id` | Verified manifest digest |
| `base_commit`, `head_commit` | Reviewed commit pair |
| `summary.verdict` | AML aggregate decision |
| `summary.reviewed_files` | Number of validated file answers |
| `summary.concern_files`, `summary.clean_files` | Counts of each verdict |
| `reviews` | Complete original per-file answer objects, in manifest order |

The aggregate has a verdict and counts. Probabilities belong to the individual
file decisions and are preserved without averaging.

## Combine text and visual reviews

When a change modifies committed images, provide one
[visual comparison request](fact-memory.md#compare-a-visual-change) per changed
binary image. Each request selects two exact memory revisions, the image path,
and a rule from the base commit. The image must exist as a regular Git blob at
both commits. The same logical repository and PR number must appear in both
observations. Supply that scope explicitly to packing and reporting:

```sh
set -e
./build/jovovich-pack --with-visual visual-memory studio/east 7 comparisons.jsonl \
  --all /path/to/repo BASE HEAD RULES.md 2 2 > batch.jsonl
./build/jovovich model.gguf tokenizer.gguf --json --with-visual visual-memory \
  < batch.jsonl > answers.jsonl
./build/jovovich-report batch.jsonl answers.jsonl \
  --with-visual visual-memory studio/east 7 > report.md
./build/jovovich-report batch.jsonl answers.jsonl \
  --with-visual visual-memory studio/east 7 --json > report.json
```

The packer enumerates every changed Git path before writing anything. Text
paths retain their patch evidence; a visual comparison cannot replace a text
decision. Each binary path must have exactly one request bound to the batch's exact
BASE/HEAD commits and that path. Missing, duplicate, foreign or unused requests
abort the pack. Other binary changes, image additions/deletions and image
renames remain unsupported. A change containing only modified images works.
The repository name is the caller's logical memory scope, as in rule memory.

The mixed manifest uses `jovovich.git-batch/2`. Its digest includes the original
ordered file/context/source items and, for visual entries, the SHA-256 of the
complete verified comparison receipt. A visual row's `visual_request` contains
the captured comparison object without surrounding JSONL whitespace. Inference
hashes those exact nested bytes. Text rows still hash the complete input line.
The model loads once and uses a fresh inference cache for each decision.

For a regular `.html` or `.htm` file at HEAD (case-insensitive extension), this
mixed mode also captures the complete committed HTML in `html_state`, including
its Git blob ID and SHA-256. The manifest binds the digest of that state. The
model reads the selected base rule and the complete after-file, and answers
whether that file satisfies the requirement. This includes unchanged elements
outside the diff hunks. The original diff, context ID and rule receipt remain
in the answer as source evidence.

Each HTML decision uses two fresh forwards: CONCERN/CLEAN and CLEAN/CONCERN.
`aml/score-html.aml` aligns their logits by meaning and averages each pair before
the ordinary float32 softmax. CONCERN still wins an exact tie; there is no fitted
threshold. The answer's `execution.file_view` names `html-head-paired/1` and
retains both prompt hashes and all four logits. Reporting rereads the HTML blob
at HEAD, rebuilds both AML prompts and recomputes the probability pair. It uses
the checkout already identified by the visual comparison, not the worktree's
current HTML. Attached trace evidence is appended to this complete-file view.

Deleted HTML paths, symlinks and other text types keep the existing diff view.
Text-only packing and archived mixed inputs without `html_state` retain their
original behavior. The complete HTML must fit the existing capture, row and
8,192-token model limits; an over-limit file does not silently lose its state.

Reporting rereads the selected historical observations, verifies their image
blobs and base rule against Git, and reconstructs the comparison receipt. The
answer must carry that exact receipt, input and prompt hashes, pinned model and
tokenizer hashes, and the AML question/options. Logits must reproduce the listed
probabilities; the semantic CONCERN/CLEAN mapping must match the option order.
CONCERN wins a tie in either order. Keep the captured nested receipt bytes intact
when moving results; rewriting their JSON formatting changes this binding.

JSON uses `jovovich.review-report/2`, with `repository`, `pull_request`, a
`visual_summary` and the common `summary`. The ordered `reviews` array retains
ordinary text answers and `jovovich.visual-review/1` answers. A CONCERN from
either kind contributes to the common total. Markdown shows each image's
before/after answer, memory revision, Git commit, image SHA-256, and quoted rule.
Missing, extra, reordered, repeated or inconsistent answers produce no report.
The selected visual journal and Git objects must remain available when reporting.

Rule-memory packing remains available: put `--remember DIR REPOSITORY KEY` or
`--recall DIR REPOSITORY KEY` before `--with-visual`. The remembered repository
must match the visual scope. The mixed report retains that rule receipt at its
root, including when the change contains only images. It does not append a
model verdict to the rule journal. This mode accepts already-attached
text execution evidence. It does not combine with `--locate`, `--snapshot` or
`--auto-snapshots`; those execution operations keep their text-batch path.
Readout adapters and canonical
boundary inference also keep their separate existing invocation.

Without `--with-visual`, v1 manifest digests and text report bytes are unchanged.

## Keep a text review in the PR's AML history

Pack with a named rule using `--remember` or `--recall`. Ordinary text reviews
can retain their complete original inputs and model answers in the PR journal:

```sh
mkdir -p review-memory
gh pr view 7 --repo studio/east \
  --json number,url,createdAt,baseRefOid,headRefOid > pr.json
./build/jovovich-report batch.jsonl answers.jsonl \
  --memory review-memory --record-pr studio/east pr.json \
  --compare-previous > report.md
./build/jovovich-replay history review-memory studio/east 7
```

The saved `evidence.review` uses `jovovich.text-review/1`, with zero visual
counts. Add `--signature MODEL.gguf TOKENIZER.gguf` to generate the report's
closing lines. Signatures stay in the published report; the journal keeps the
original model answers and their inference clocks. Publishing the same answers
with or without a signature identifies the same observation. Rule memory stays
unchanged. Text reviews use the same transaction, limits, scope isolation and
offline comparison commands described below. Execution/snapshot finding jobs
continue to use their separate history path and do not accept `--compare-previous`.

## Keep a mixed review in the PR's AML history

Pack with a named rule using `--remember` or `--recall` as above. To save the
validated report, supply both `--memory` and `--record-pr`. The history and
visual-memory directories may differ. Fetch the PR's actual metadata, including
its opening date and exact base/head revisions:

```sh
mkdir -p review-memory
gh pr view 7 --repo studio/east \
  --json number,url,createdAt,baseRefOid,headRefOid > pr.json
./build/jovovich-report batch.jsonl answers.jsonl \
  --with-visual visual-memory studio/east 7 \
  --memory review-memory --record-pr studio/east pr.json > report.md
./build/jovovich-replay history review-memory studio/east 7
./build/jovovich-replay history review-memory studio/east 7 HEAD_SHA
```

The repository and PR number must match the visual scope; metadata revisions
must match the batch. The existing per-PR AML journal stores `evidence.review`
with schema `jovovich.mixed-review/1`: aggregate counts, visual counts, and each
file's complete input and answer. HTML state, both prompt hashes and raw logits,
visual observations, model hashes, rule provenance and inference clocks survive
unchanged. The outer observation dates PR opening and successful publication
separately with JANUS.CALENDAR.

An exact publication retry, including switching Markdown to JSON, keeps one
observation and its first publication clock. A new answer receipt is a new
observation. The journal permits 256 distinct observations per PR and up to
1 MiB for each complete stored observation, including its enclosing metadata.
The AML checkpoint also has a total 64 MiB limit.
Validation, capacity or persistence failure emits no report and leaves the
previous checkpoint intact. Rule and visual checkpoints remain unchanged.

History reading requires neither Git nor the model nor the visual journal.
It validates each selected model observation against its saved evidence digest
before emitting the history. A model-review-only history has status `reviewed`;
deterministic execution findings retain `checked`. Model answers occupy
`evidence.review`, with `evidence.findings` empty, and supply no snapshot
coverage. Existing execution and snapshot history queries keep their behavior.

### Compare two recorded reviews

List the text and mixed reviews in one PR, then select two exact observation IDs:

```sh
./build/jovovich-replay reviews review-memory studio/east 7
./build/jovovich-replay reviews review-memory studio/east 7 \
  --compare BEFORE_OBSERVATION_ID AFTER_OBSERVATION_ID
```

The existing `jovovich.mixed-review-index/1` format indexes both text and mixed
receipts. It gives each evidence SHA-256, its
one-based ordinal in the complete PR journal, batch ID, base/head revisions,
rule receipt, publication clock and counts. Repeated evaluations of one head
can therefore be selected individually. Execution-only entries retain their
positions in the journal and are omitted from this index.

The earlier ID must precede the later ID in this journal's insertion order.
`jovovich.mixed-review-comparison/1` retains both complete original observations
and aligns their files by exact Git path. Per-file `before`/`after` references
give zero-based positions in those original file arrays and the saved verdicts.
The array keeps the earlier review's path order, then appends newly reviewed
paths in the later review's order. AML classifies each pair and counts the results:

| Transition | Earlier review | Later review |
| --- | --- | --- |
| `concern_to_clean` | CONCERN | CLEAN |
| `clean_to_concern` | CLEAN | CONCERN |
| `unchanged_concern` | CONCERN | CONCERN |
| `unchanged_clean` | CLEAN | CLEAN |
| `first_review` | Path absent | Path reviewed |
| `not_reviewed_after` | Path reviewed | Path absent |
| `not_comparable` | Different rule, model, policy or review kind | Changed identities listed in `reasons` |

Compatibility requires the same named rule receipt and selected requirement.
Model identities include text/tokenizer hashes and the vision hashes in both
image observations. Policy identities include the question, HTML/trace/boundary
view, readout, visual memory key, option order and image pixel budget. Every
changed identity is reported; a missing file has a `null` reference, and a
rename produces one absent path and one new path.

Both commands are read-only and work without Git, model files or the visual
journal. The index validates evidence digests before filtering entries. Selected
comparisons verify both original records; unknown, repeated, reversed or
ambiguous IDs fail without partial output. Appending later observations leaves
a comparison between existing IDs byte-identical. Ordinary `history` output
and stored records retain their format.

### Bring the previous review into the report

Add `--compare-previous` when recording a text or mixed review. For a mixed review:

```sh
./build/jovovich-report batch.jsonl answers.jsonl \
  --with-visual visual-memory studio/east 7 \
  --memory review-memory --record-pr studio/east pr.json \
  --compare-previous > report.md
```

The report appends a **Since the previous review** section with the two
observation IDs, journal positions, head revisions and a file-by-file table.
The preceding model review is selected within this repository and PR by journal
insertion order. Execution-only entries retain their positions and are skipped.
A changed rule, model, policy or review kind appears in the table; a missing
path is marked **Not reviewed this time**.

With `--json`, `review_observation` gives the current receipt's indexed identity
and `review_comparison` contains the exact comparison returned by `replay reviews
--compare`, including both complete observations. The first model review has
`review_comparison: null` and Markdown explicitly reports no earlier review.

Selection, comparison and journal publication share the writer lock. The whole
report is rendered and checked before committing. A failed comparison, report
write or checkpoint save publishes no report; a failed render or comparison
leaves the journal intact. A retry of an existing observation uses its original
predecessor and clock, even after later reviews arrive. The flag requires
`--memory` and `--record-pr`; mixed batches also require `--with-visual`.
Reports without it retain their bytes.

## Include verified findings in the PR comment

Give the report the project repository and the driver that measured the batch.
It reproduces the checks after validating all model answers. A located
regression includes its head line range, quoted rule and observations. Deleted
lines use base coordinates. Ambiguous results list the qualifying ranges.

```sh
build/jovovich-report replayed.jsonl answers.jsonl --locate "$repo" "$driver" --memory "$memory"
```

With `--memory DIR`, a cited case is read from the AML journal by its original
input digest under the repository, rule, file and driver used for this review.
The comment includes the earlier measurement and its own rule receipt, including
when a newer receipt supersedes it. An unavailable or conflicting citation stops
the report. Omit the memory option to report fresh execution with its recorded reference.

Add `--snapshot REPO RENDER_DRIVER FILE` for each expected output to regenerate.
Markdown puts verified checks above the file votes and diffs. JSON retains all
findings, including successful checks, in `verified_findings`. These commands
write the comment to stdout.

## Recorded native run

[`examples/batch-20261106`](../examples/batch-20261106/) contains an actual
NoTorch model run over a controlled two-file Git fixture. Its commits and rules
are reproducible from the first two commits in `tests/check_batch.sh` using
Git's SHA-1 object format.

| File and change | CONCERN | CLEAN | Verdict |
| --- | ---: | ---: | --- |
| `math.c`: retain `square(x) == x * x` while naming the intermediate result | 22.4023% | 77.5977% | CLEAN |
| `status.c`: add libcurl despite the standard-library-only rule | 84.5038% | 15.4962% | CONCERN |

The resulting report is **CONCERN**, with one file in each category. The saved
inputs, live answers, Markdown, JSON and run metadata preserve the complete
execution. The model performed zero training updates and generated zero tokens.

`make check` covers all-clean, mixed and tied file decisions, Markdown output,
14 incomplete/inconsistent-report refusals, the 64/65-file boundary and atomic
refusal of a batch containing a binary change. These protocol checks use
explicitly synthetic probability fixtures. The same checks pass with SHA-256
Git objects. Changing the AML threshold from `> 0` to `> 1` makes the mixed-case
verification fail.

## Select snapshot checks for a repository

Keep a local policy with the operator's renderer. Set its repository to the
same owner/name used to pack the AML rule. For example, a policy for inih
matches its expected test outputs with one shell-style path pattern.

```sh
renderer_sha=$(shasum -a 256 < "$renderer" | awk '{print $1}')
jq -n --arg sha "$renderer_sha" '{
  schema: "jovovich.snapshot-routes/1", repository: "benhoyt/inih",
  harness_sha256: $sha, paths: ["tests/baseline_*.txt"]
}' > "$policy"
build/jovovich-report batch.jsonl answers.jsonl --memory "$memory" \
  --auto-snapshots "$checkout" "$renderer" "$policy"
```

Reuse this policy for later PRs. The report authenticates the named rule in
AML memory and checks the complete changed-path list against Git. Patterns
match whole paths, are case-sensitive, and keep wildcards within one path
component. A leading dot in a component must be matched explicitly. Multiple
patterns can select the same file. It receives one snapshot check.

The renderer is pinned by SHA-256 before execution. Each chosen regular file
is regenerated against the reviewed head. A reproducible mismatch includes
the file, line, byte column and differing text. JSON retains the model votes
and includes `snapshot_coverage` with match counts, the policy and renderer
digests, and every skipped path with its reason. Deleted paths, non-regular
head entries and paths outside the policy are identified separately. Add
`--locate "$checkout" "$execution_driver"` to reproduce execution findings
in the same report.

## Keep snapshot results in the PR's AML history

Pass the GitHub PR metadata described in [counterexample history](counterexamples.md#when-a-pull-request-opened-and-which-revisions-were-checked)
when generating either report format. The completed report records its findings,
coverage, exact Git revisions and JANUS verification time in one checkpoint
update. Identical evidence reuses its observation. A run whose policy skips
every file records those skips.

```sh
build/jovovich-report batch.jsonl answers.jsonl --memory "$memory" \
  --auto-snapshots "$checkout" "$renderer" "$policy" --record-pr "$owner_repo" pr.json
build/jovovich-replay history "$memory" "$owner_repo" "$number" \
  --snapshot "$checkout" "$tip_sha" "$file"
```

The query walks the requested commit's first-parent history. It returns
recorded checks for that file in Git order, with their original timestamps.
A mismatch includes its line, byte column, expected and regenerated text.
Its `first_checked_match` is the earliest later verified match on that
line with the same AML rule receipt, policy digest and renderer digest.
A null value means there is no such observation through this tip.
Contradictory measurements at a commit appear as `conflicting` for that
rule and renderer. AML uses an unambiguous match for recovery.
`status_at_head` describes the requested SHA itself. A skipped or
unmeasured file at that SHA is `unverified`. The ordinary PR history
continues to include execution-only entries from older checkpoints.

When reviewing a new PR with the same command, the Markdown comment cites
earlier mismatches under **Earlier snapshot checks**. JSON exposes the same
citations in `prior_snapshot_cases`. Each currently measured file gets at most
one citation, from the highest-numbered earlier PR in the same repository
with eligible evidence. The file, full rule receipt, routing policy and
renderer must match. The citation names the source PR, line, byte column,
differing bytes, mismatch commit and first later match verified in that PR.
A null byte field denotes end of file. Measurements which disagree on the regenerated bytes at one commit are conflicting.

The new PR's base bounds the history search. Git follows first parents when
they contain the cited mismatch. At the merge that introduced the mismatch,
the search follows its source branch. An untested merge tip can therefore
lead back to a tested repair. A null recovery leaves the old mismatch open
in the cited observations. Current checks stay in `verified_findings`, and
the journal records the new PR's own evidence.

### Remember a squash merge

After the merge, fetch the merged GitHub PR metadata. Supply the landing
SHA from the integration event separately. Run this while both the source
head and the landed commit are available locally. Reuse the final batch
previously recorded for that PR, its AML memory, policy and renderer.

```sh
gh pr view "$number" --repo "$owner_repo" \
  --json number,url,createdAt,baseRefOid,headRefOid,state,mergedAt,mergeCommit > merged.json
build/jovovich-replay land "$checkout" "$renderer" "$policy" \
  --record-pr "$memory" "$owner_repo" merged.json "$landing_sha" < final-source-batch.jsonl
build/jovovich-replay history "$memory" "$owner_repo" "$number" "$landing_sha"
```

The command binds the repository, PR, reviewed base/head and event SHA to
the supplied GitHub record. Git must show a single-parent integration
on a descendant of the reviewed base, with the source head outside its
ancestry and the rule still applicable at its parent. The renderer checks
the final batch's routed snapshots on the landed tree. It also rechecks
earlier mismatches on the source's first-parent line, including files
reverted out of the final diff. The combined path limit is 64. Missing and
non-regular files retain their coverage reasons.

The resulting AML observation keeps the original check identifiers and
source Git order. JANUS records GitHub's merge instant in
`evidence.landing.merged_at` and the actual verification instant in
`checked_at`. A repeat of the same evidence reuses the original observation.
A new source observation recorded during rendering requires a retry.

A later PR can cite these checks when its base includes the landed SHA,
even in a fresh clone after the source branch was removed. Its citation
includes `landing.source_head`, `source_status`, `commit` and `status`.
For example, a source fix can be `met` and its landing `mismatch`. An earlier
source mismatch can also have the squash commit as its first verified match.
Without a recorded landing, the usual Git ancestry search applies.

### Compare what was known about the same commit

Run the query for one repository, PR, full commit SHA and path. The two UTC
cutoffs include observations through the specified millisecond. A whole
second denotes its start. Both views use the original JANUS `checked_at`.

```sh
build/jovovich-replay history "$memory" "$owner_repo" "$number" \
  --snapshot "$checkout" "$commit" "$file" --compare-known-at "$from" "$to"
```

Each rule, routing policy and renderer has its own stream. Its `before` and
`after` contain the verdict and exact receipt IDs. `new_checks` gives the
timestamps and results added in the interval, including byte-level findings
or skip reasons. Conflicting observations on the same SHA remain visible.
An empty stream list means there were no checks of this file by the second
cutoff. Pass `--through JOURNAL_HEAD` with the returned `journal_head` to
repeat a reading against the same prefix after more observations arrive.
To compare a saved answer to the current journal, use its ending cutoff as
`from` and pass its `journal_head` as `--from-journal`. A receipt added later
can then appear in `new_checks` even when its check time falls inside the
earlier window. Both journal identities are included in the result.
