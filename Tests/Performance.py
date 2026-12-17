"""CPU-only checks. No machine timing assumptions, no external programs."""
import copy
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
from measurements import calibrate, compare, identity, load, order, record, save, series, summarize
from Trace import convert, summary
from Summary import compact
from Travel import stages
import Workers

REFERENCE = {"revision": "1C", "sha256": "a2" * 32}
LIMITS = {"stepMs": {"absolute": .25, "relative": .05, "reason": "Control sample"},
          "uploadMs": {"absolute": .5, "relative": .1, "reason": "Control sample"}}


def observations(*, identical=False, step=0, upload=0):
    context = dict(hardware="fixed", inputs="replay", configuration="Release", driver="test",
                   cache="warm", workers=4, resolution="1920x1080", presentation="offscreen",
                   quality="high", instrumentation="counters")
    builds = {"reference": REFERENCE, "candidate": REFERENCE if identical else
              {"revision": "2A", "sha256": "3d" * 32}}
    batch = series("Example", 4, context, builds, {"world": "fixture"})
    for n, side in enumerate(order(4)):
        metrics = {"stepMs": 6 + (step if side == "candidate" else 0),
                   "uploadMs": (n // 2) * 2 + (upload if side == "candidate" else 0)}
        record(batch, side, metrics, dict(batch["expected"]))
    return batch


class TraceFormat(unittest.TestCase):
    def setUp(self):
        events = [dict(kind=kind, unit=unit, atNs=1000000, durationNs=duration, value=13,
                       frame="42", tick="102", world="35", submission="75", thread=3,
                       failed=False, sequence=str(i), label='A\\"lamp')
                  for i, (kind, unit, duration) in enumerate((
                      ("frame", "span", 300), ("gpuFrame", "ns", 0), ("workingSet", "bytes", 0),
                      ("dispatchDelay", "span", 50)), 1)]
        self.data = dict(schema=1, session="34", version="11", enabled=False, missed="0",
                         latest="4", next="4", capacity=64, retained=4, events=events)

    def test_external(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "trace.json"
            convert(self.data, path)
            rows = load(path)["traceEvents"]
            self.assertEqual([x["name"] for x in rows if x["ph"] == "X"], ['frame/A\\"lamp'])
            self.assertEqual([x["args"] for x in rows if x["ph"] == "C"],
                             [{"ns": 13}, {"bytes": 13}, {"ns": 50}])
            self.assertEqual(rows[1]["args"]["submission"], "75")
            self.assertEqual(rows[0]["dur"], 0.3)
            with self.assertRaises(FileExistsError):
                convert(self.data, path)

    def test_partial(self):
        self.assertTrue(summary(self.data)["completeHistory"])
        self.data["events"].pop(0)
        self.data.update(missed="1", retained=3)
        self.assertFalse(summary(self.data)["completeHistory"])
        self.data["events"][0]["sequence"] = "1"
        with self.assertRaises(ValueError):
            summary(self.data)

    def test_interpretation(self):
        self.data["events"][1]["durationNs"] = 1
        with self.assertRaises(ValueError):
            summary(self.data)

    def test_numeric_identity(self):
        for value in (1, "01", " 1", "١", "+1", "0x1", "18446744073709551616"):
            self.data["events"][0]["frame"] = value
            with self.assertRaises(ValueError):
                summary(self.data)


class Travel(unittest.TestCase):
    def test_prepared_binding(self):
        setup = dict(frame="10", tick="35", world="8", thread=9, unit="span", kind="renderStage")
        activation = dict(setup, frame="13", tick="45")
        step = dict(setup, label="streamStep", atNs=10, durationNs=50, value=32 << 20)
        stages_before = [dict(setup, label=label, atNs=11 + i, durationNs=2, value=5)
                         for i, label in enumerate(("staticUpload", "materials", "surfaceCache", "rayScene"))]
        marker = dict(activation, label="preparedBinding", atNs=81, durationNs=2, value=2)
        events = [step, *stages_before, marker,
                  dict(activation, kind="allocatorActive", label="geometryOverlap", atNs=90,
                       durationNs=0, value=700, unit="bytes"),
                  dict(activation, kind="graphicsInstall", atNs=80, durationNs=20)]
        visit = dict(frame=13, worldTick=45, worldId="8", tick=73, activateNs=4_000_000)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work)
            for i, change in enumerate(({}, {"frame": "13"}, {"world": "9"}, {"value": (32 << 20) + 1},
                                        {"durationNs": 1}, {"thread": 8}, {"tick": "36"})):
                folder = path / str(i)
                folder.mkdir()
                save(folder / "Trace.json", dict(events=[dict(step, **change), *events[1:]]))
                if change:
                    with self.assertRaises(ValueError):
                        stages(folder, [visit])
                else:
                    self.assertEqual(stages(folder, [visit])["staticUploadBytes"], 5)
                    self.assertEqual(visit["prepared"], 2)
                    self.assertNotIn("staticUpload", visit["stagesNs"])
                    self.assertEqual(visit["preparedNs"]["staticUpload"], 2)

    def test_world_and_upload_association(self):
        events = []
        visits = []
        for i in range(4):
            common = dict(frame=str(100 * (i+1)), tick="40", world=str(i+1), thread=1)
            for name in ("staticUpload", "materials", "surfaceCache", "rayScene", "geometryOverlap"):
                memory = name == "geometryOverlap"
                events.append(dict(**common, kind="allocatorActive" if memory else "renderStage",
                                   label=name, atNs=i*1000 + 1, durationNs=0 if memory else 5,
                                   unit="bytes" if memory else "span", value=100 + i))
            events.append(dict(**common, kind="graphicsInstall", atNs=i*1000, durationNs=100))
            visits.append(dict(frame=int(common["frame"]), worldTick=40, worldId=common["world"],
                               tick=400*(i+1), activateNs=10_000_000 + i*2_000_000))
        with tempfile.TemporaryDirectory() as work:
            path = Path(work)
            save(path / "Trace.json", dict(events=events))
            self.assertEqual(stages(path, visits), dict(activationMedianMs=13, activationWorstMs=16,
                            maxOverlapBytes=103, staticUploadBytes=406))
            self.assertEqual([v["tableBytes"] for v in visits], [0] * 4)
            visits[-1]["worldId"] = visits[0]["worldId"]
            with self.assertRaises(ValueError):
                stages(path, visits)
            visits[-1]["worldId"] = "4"
            visits[-1]["worldTick"] = visits[-1]["tick"]
            with self.assertRaises(ValueError):
                stages(path, visits)
            visits[-1]["worldTick"] = 40
            double = path / "duplicate"
            double.mkdir()
            save(double / "Trace.json", dict(events=[*events, events[0]]))
            with self.assertRaises(ValueError):
                stages(double, visits)


class WorkersTest(unittest.TestCase):
    def test_pairs(self):
        sample = {"batch": {"p99": 51000}, "pool": {"p99": 105000}}
        self.assertTrue(Workers.differences([sample]*8, "p99")["slower"])
        lines = ["Round,Workers,Mode,Tick,ElapsedNs,Hash\n"]
        for w in (1, 4):
            for r in range(8):
                for mode in (("pool", "batch") if r % 2 else ("batch", "pool")):
                    for t in range(1, 129):
                        lines.append(f"{r},{w},{mode},{t},90000,{Workers.HASH}\n")
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "control.csv"

            def measure(rows):
                path.write_text("".join(rows), encoding="utf-8")
                return Workers.compare(path)

            self.assertFalse(measure(lines)["review"])
            self.assertTrue(measure(lines[:-1] + [lines[-1].replace(",90000,", ",8400000,")])["review"])
            for variant in (lines[:-1], lines + lines[-1:], lines[:1] + lines[2:4] + lines[1:2] + lines[4:],
                            lines[:-1] + [lines[-1].replace(Workers.HASH, "0")]):
                with self.assertRaises(ValueError):
                    measure(variant)


class Performance(unittest.TestCase):
    def setUp(self):
        self.policy = calibrate(observations(identical=True), LIMITS)

    def test_deadlines(self):
        result = summarize([1000/120, 12, 1000/60, 17], deadlines=(60, 120))
        self.assertEqual((result["over60Hz"], result["over120Hz"]), (1, 3))
        self.assertEqual(len(result["samples"]), 4)
        self.assertNotIn("p99", result)
        self.assertNotIn("p95", result)
        self.assertEqual(summarize(list(range(1, 101)))["p99"], 99)
        for value in ([], [True], [-1], [float("inf")], [float("nan")]):
            with self.assertRaises(ValueError):
                summarize(value)

    def test_steady(self):
        for delta in (-.5, 0, .29):
            self.assertEqual(compare(observations(step=delta), self.policy)["status"], "within")

    def test_repeat(self):
        a = observations(step=1)
        self.assertEqual(compare(a, self.policy)["status"], "repeat")
        b = observations(step=2)
        result = compare(a, self.policy, b)
        self.assertEqual(result["status"], "blocked")
        self.assertEqual(result["confirmed"], ["stepMs"])
        self.assertEqual(compare(a, self.policy, observations(upload=1))["status"], "repeat")
        self.assertEqual(compare(a, self.policy, observations())["status"], "within")

    def test_false_confirmation(self):
        a = observations(step=1)
        b = copy.deepcopy(a)
        self.assertEqual(compare(a, self.policy, b)["status"], "inconclusive")
        b["id"] = observations()["id"]
        self.assertEqual(compare(a, self.policy, b)["status"], "inconclusive")
        self.assertEqual(compare(a, self.policy, observations(identical=True))["status"], "inconclusive")

    def test_duplicate_identity(self):
        a = observations(step=1)
        b = observations(step=1)
        b["runs"][1]["id"] = a["runs"][3]["id"].upper()
        self.assertEqual(compare(a, self.policy, b)["status"], "inconclusive")
        b = observations(step=1)
        b["id"] = a["id"].upper()
        self.assertEqual(compare(a, self.policy, b)["status"], "inconclusive")
        b = observations(step=1)
        b["id"] = b["runs"][0]["id"]
        self.assertEqual(compare(b, self.policy)["status"], "inconclusive")

    def test_malformed_policy(self):
        for change in (dict(minPairs=-2), dict(minPairs=True), dict(minPairs=3), dict(calibration="unknown"),
                       dict(schema=True)):
            self.assertEqual(compare(observations(), {**self.policy, **change})["status"], "inconclusive")
        self.policy["metrics"]["stepMs"]["reason"] = ""
        self.assertEqual(compare(observations(), self.policy)["status"], "inconclusive")

    def test_milestone(self):
        series_data = observations()
        fields = dict(path="private", cacheBytes=12, pipelineHits=1,
                      steadyIntervalMs=summarize([10, 5], deadlines=(60, 120)))
        series_data["runs"][0]["details"] = fields
        series_data["firstUse"] = [dict(side="reference", details=dict(cacheBytes=0))]
        saved = compact(series_data)
        self.assertEqual(saved["privateCachePreparations"], 1)
        self.assertEqual(saved["observations"][1]["steadyIntervalMs"]["over120Hz"], 1)
        self.assertNotIn("path", saved["observations"][1])
        self.assertEqual(saved["observations"][0]["cacheBytes"], 0)

    def test_single_spike(self):
        a = observations()
        a["runs"][1]["metrics"]["stepMs"] = 100
        self.assertEqual(compare(a, self.policy)["status"], "within")

    def test_context(self):
        for field in observations()["context"]:
            a = observations()
            a["context"][field] = "changed"
            self.assertEqual(compare(a, self.policy)["status"], "inconclusive")
        a = observations()
        a["runs"][2]["context"] = dict(a["context"], workers=3)
        self.assertEqual(compare(a, self.policy)["status"], "inconclusive")

    def test_partial(self):
        for change in (lambda a: a["runs"].pop(), lambda a: a["runs"][0].pop("metrics"),
                       lambda a: a["runs"][2]["metrics"].update(stepMs=float("nan")),
                       lambda a: a["runs"][1].update(side="reference"),
                       lambda a: a.update(schema=2), lambda a: a.update(id="invalid"),
                       lambda a: a["runs"][1].update(id=a["runs"][0]["id"])):
            result = observations()
            change(result)
            self.assertEqual(compare(result, self.policy)["status"], "inconclusive")

    def test_correctness(self):
        bad = observations(step=-4)
        bad["runs"][5]["outcome"]["world"] = "changed"
        self.assertEqual(compare(bad, self.policy)["status"], "failed")
        self.assertEqual(compare(observations(step=1), self.policy, bad)["status"], "failed")
        a = observations()
        a["runs"][0] = dict(a["runs"][0], failure="crash")
        self.assertEqual(compare(a, self.policy)["status"], "failed")
        self.assertEqual(compare({"failure": "no frames"}, self.policy)["status"], "failed")
        self.assertEqual(compare(observations(step=1), self.policy, {"failure": "no frames"})["status"], "failed")
        failed = observations(identical=True)
        failed["runs"][1]["failure"] = "verification failed"
        with self.assertRaises(ValueError):
            calibrate(failed, LIMITS)

    def test_freeze(self):
        with self.assertRaises(ValueError):
            calibrate(observations(), LIMITS)
        noise = calibrate(observations(identical=True, step=.5), LIMITS)
        self.assertEqual(compare(observations(step=.8), noise)["status"], "within")
        self.assertEqual(compare(observations(step=1.1), noise)["status"], "repeat")

    def test_non_destructive(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "summary.json"
            save(path, self.policy)
            with self.assertRaises(FileExistsError):
                save(path, {})
            self.assertEqual(identity(load(path)), identity(self.policy))
            broken = Path(work) / "ambiguous.json"
            broken.write_text('{"schema": 1, "schema": 2}')
            with self.assertRaises(ValueError):
                load(broken)


if __name__ == "__main__":
    unittest.main()
