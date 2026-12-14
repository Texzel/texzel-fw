# fielddiag

Tools for the field diagnostics of the Texzel firmware. The formats are in `docs/diagnostics.md`. Python 3 and the standard library only.

Run them with the launcher `tools/mfdiag` or with `python3 -m fielddiag` from the `tools` directory.

## Commands

* `mfdiag check FILE` checks a raw capture or a bundle (CRC, line count, schema). A capture may hold console noise, `# ` progress lines and several dumps; the last complete dump is used. A run without a `done` record is a warning, a bad CRC is an error.
* `mfdiag bundle DUMP -o out.mfdiag [--tester ID] [--keep-clips]` makes a bundle. Only schema fields are kept. The device id, anything address shaped and, by default, audio clips are removed. Without `--tester` the id is read from `$FIELDDIAG_HOME/tester_id` (default `~/.config/fielddiag/tester_id`) and made on first use.
* `mfdiag verify BUNDLE...` checks the trailer and the schema.
* `mfdiag report BUNDLE... [--json] [--labels labels.csv]` is a per board report. The false trigger and miss rates need a labels file with the header `boot,from_s,to_s` (ranges of real speech in log time). Rates are at minute granularity, and the false trigger rate is per hour of log.
* `mfdiag compare BUNDLE... [--json]` compares testers. Outliers are marked with a star (modified z score above 3.5).
* `mfdiag profile BUNDLE... [--format json|conf] [--allow-sim]` suggests a board profile. Only `CONFIG_MF_PREROLL_BYTES` is read by the firmware today. The other CONFIG lines are printed commented out as proposed.
* `mfdiag ppk2 BUNDLE CAPTURE.csv [--offset S | --auto-align] [--ina219] [-o out]` fills the phase currents from a Nordic PPK2 export (`Timestamp(ms)`, `Current(uA)`) or an INA219 style file (`time_s,current_ma`).
* `mfdiag synth bench|log -o FILE` makes synthetic data for demos and tests.

Exit codes: 0 ok, 1 problems found, 2 usage.

## Files

`schema.json` holds the record kinds and the metric table. After changing `tests/fixtures/fielddiag/metrics.tsv` or `schema.json`, run `python3 tools/fielddiag/gen_schema.py`, which also writes `web/bench/schema.js`.

The page in `web/bench/` implements the same bundle rules in JavaScript. Numbers are written by one rule in both: integers without a decimal point, other numbers in fixed notation with at most six decimals.

## Tests

    python3 -m unittest discover -s tools/fielddiag/tests -t tools
    node web/bench/test_mfdiag.js
