"""CPU-only checks. No machine timing assumptions, no external programs."""
import copy
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Tools/Performance"))
from CompareFrames import compare_frames
from measurements import calibrate, compare, identity, load, order, record, save, series, summarize
from Trace import convert, summary
from Summary import compact
from Startup import pipeline_jobs, pipeline_memory
from Travel import stages
import FramePacing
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


class StartupPipelines(unittest.TestCase):
    setup = dict(atNs=10, durationNs=5_000_000)
    pipeline = dict(atNs=20, durationNs=4_000_000, value=0)

    def trace(self, count=25, workers=6):
        batch = dict(kind="batch", label="frame", value=workers, atNs=25, durationNs=2_000_000)
        jobs = [dict(kind="pipelineJob", label=f"shader{i}", value=256, thread=1+i % workers,
                     atNs=30+i, durationNs=1) for i in range(count)]
        return dict(events=[batch, *jobs], counters=[dict(kind="pipelineJob", count=str(count), failures="0")])

    def test_pipeline_heap_probes(self):
        setup = dict(atNs=10, durationNs=100)
        pipeline = dict(atNs=20, durationNs=70)
        def measure(events):
            return pipeline_memory(dict(events=events), setup, pipeline)
        frames = [dict(kind="driverLocal", value=100, atNs=200)]
        self.assertIsNone(measure(frames))
        events = [dict(kind=kind, label=label, atNs=stamp, value=stamp * scale)
                  for label, stamp in (("beforePipelines", 19), ("afterPipelines", 91))
                  for kind, scale in (("driverLocal", 2), ("driverBudget", 3))]
        self.assertEqual(measure(events + frames), {
            "beforePipelines": {"driverLocal": 38, "driverBudget": 57},
            "afterPipelines": {"driverLocal": 182, "driverBudget": 273}})
        for invalid in (events[:-1], events + events[:1],
                        [dict(events[0], atNs=9)] + events[1:],
                        [dict(events[0], atNs=21)] + events[1:],
                        events[:-1] + [dict(events[-1], atNs=89)],
                        events[:-1] + [dict(events[-1], value=-1)]):
            with self.assertRaises(ValueError):
                measure(invalid)

    def test_dynamic_lanes(self):
        for count, lanes, requested in ((25, 6, 0), (3, 3, 0), (1, 1, 0), (17, 1, 1), (12, 8, 8)):
            with self.subTest(count=count, lanes=lanes):
                trace = self.trace(count, lanes)
                pipeline = dict(self.pipeline, value=requested)
                log = f"Startup pipelines {count} jobs, {lanes} workers, 2.4 ms elapsed"
                for evidence in (log, ""):
                    self.assertEqual(len(pipeline_jobs(trace, self.setup, pipeline, evidence)), count)
                del trace["counters"]
                self.assertEqual(len(pipeline_jobs(trace, self.setup, pipeline, log)), count)

    def test_legacy_job_count(self):
        trace = self.trace()
        del trace["counters"]
        batch = trace["events"][0]
        del batch["label"]
        batch["value"] = 25
        for log in ("", "Startup pipelines 25 jobs, 6 workers, 4 ms elapsed"):
            self.assertEqual(len(pipeline_jobs(trace, self.setup, self.pipeline, log)), 25)
        batch["value"] -= 1
        with self.assertRaises(ValueError):
            pipeline_jobs(trace, self.setup, self.pipeline, "")

    def test_missing_work(self):
        trace = self.trace()
        trace["events"].pop()
        with self.assertRaises(ValueError):
            pipeline_jobs(trace, self.setup, self.pipeline, "")
        del trace["counters"]
        for log in ("", "Startup pipelines 25 jobs, 6 workers, 4 ms elapsed"):
            with self.assertRaises(ValueError):
                pipeline_jobs(trace, self.setup, self.pipeline, log)

    def test_incomplete_counters(self):
        log = "Startup pipelines 25 jobs, 6 workers, 4 ms elapsed"
        trace = self.trace()
        counter, = trace.pop("counters")
        for changes in (dict(schema=1), dict(counters=[]), dict(counters=[dict(counter, kind="batch")]),
                        dict(counters=[counter, counter])):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                pipeline_jobs(dict(trace, **changes), self.setup, self.pipeline, log)

    def test_reported_time(self):
        prefix = "Startup pipelines 25 jobs, 6 workers,"
        for value in ("2", "3.5e+00", "1.999", "4.004"):
            self.assertEqual(len(pipeline_jobs(self.trace(), self.setup, self.pipeline,
                                               f"{prefix} {value} ms elapsed")), 25)
        for suffix in ("", " 3 ms", " 3 ms elapsed extra", " NaN ms elapsed", " -1 ms elapsed",
                       " 1e309 ms elapsed", " 1.98 ms elapsed", " 4.02 ms elapsed", " 90000 ms elapsed"):
            with self.subTest(suffix=suffix), self.assertRaises(ValueError):
                pipeline_jobs(self.trace(), self.setup, self.pipeline, prefix + suffix)
        # Six significant digits at long compilation times.
        enclosing = dict(self.pipeline, durationNs=76_057_756_789)
        self.assertEqual(len(pipeline_jobs(self.trace(), enclosing, enclosing,
                                           prefix + " 76057.8 ms elapsed")), 25)

    def test_inconsistent_reports(self):
        log = "Startup pipelines 25 jobs, 6 workers, 4 ms elapsed"
        for invalid in (log.replace("25 jobs", "24 jobs"), log.replace("6 workers", "5 workers"),
                        log + "\n" + log, "Startup pipelines 25"):
            with self.subTest(log=invalid), self.assertRaises(ValueError):
                pipeline_jobs(self.trace(), self.setup, self.pipeline, invalid)
        for change in (lambda t: t["events"].pop(0), lambda t: t["events"].append(t["events"][0]),
                       lambda t: t["events"][0].update(value=5), lambda t: t["events"][1].update(atNs=21),
                       lambda t: t["counters"][0].update(failures="1")):
            trace = self.trace()
            change(trace)
            with self.assertRaises(ValueError):
                pipeline_jobs(trace, self.setup, self.pipeline, "")


class FramePacingTest(unittest.TestCase):
    header = ("Frame,Phase,GpuMs,FrameMs,IntervalMs,CpuWait,TextureBytes,Promotions,"
              "Evictions,MissingLayers,cosmic.textureUpload")
    rows = ["1,first,80,2,,0,0,0,0,2,", "2,warmup,10,3,3,0,1024,2,1,1,0.2",
            "3,steady,35,3,3,1,0,0,0,1,", "4,steady,11,4,4,1,1024,1,1,0,0.1",
            "5,cut,40,4,4,0,0,0,0,0,", "6,steady,12,8,8,7,0,0,0,0,",
            "7,capture,100,200,200,0,0,0,0,0,", "8,steady,10,3,200,1,0,0,0,0,"]

    def report(self, rows, header=None, **options):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "Frames.csv"
            path.write_text("\n".join([header or self.header, *rows]), encoding="utf-8-sig")
            return FramePacing.analyze(path, **options)

    def test_preceding_submission_and_window(self):
        data = self.report(self.rows, start=3, end=8, expected_frames=8, threshold_ms=25)
        self.assertEqual(data["afterPromotion"]["GpuMs"]["samples"], [35])
        self.assertEqual(data["other"]["GpuMs"]["samples"], [11, 12, 10])
        self.assertEqual(data["afterPromotionDeltaMs"], 24)
        self.assertEqual(data["afterPromotion"]["overThreshold"], 1)
        self.assertEqual(data["steady"]["IntervalMs"]["samples"], [3, 4, 8])
        self.assertEqual(data["steady"]["cosmic.textureUpload"]["samples"], [.1])
        self.assertEqual(data["steady"]["uploadBytes"], 1024)
        self.assertEqual(data["afterPromotion"]["uploadBytes"], 0)
        self.assertEqual(data["lastMissingLayers"], 0)
        self.assertNotIn("p99", data["steady"]["GpuMs"])
        self.assertIsNone(self.report(self.rows, start=4)["afterPromotion"])
        self.assertIsNone(self.report(self.rows, end=3)["afterPromotionDeltaMs"])

    def test_nearest_rank(self):
        rows = [self.rows[0]] + [f"{i+1},steady,{i},1,1,0,0,0,0,0," for i in range(1, 101)]
        steady = self.report(rows, threshold_ms=95)["steady"]
        self.assertEqual(steady["overThreshold"], 5)
        self.assertEqual(steady["GpuMs"], dict(count=100, mean=50.5, median=50.5, max=100, p95=95, p99=99))

    def test_invalid(self):
        for options in (dict(start=5, end=3), dict(end=2), dict(end=9), dict(expected_frames=9),
                        dict(threshold_ms=float("nan")), dict(header=self.header + ",GpuMs")):
            with self.subTest(options=options), self.assertRaises(ValueError):
                self.report(self.rows, **options)
        for row in ("3,steady,2", self.rows[2] + ",0", self.rows[3], self.rows[2].replace("steady", "first"),
                    *(self.rows[2].replace("35", x) for x in ("", "NaN", "inf", "-5")),
                    self.rows[2].replace(",0,0,0,", ",0,-1,0,")):
            with self.subTest(row=row), self.assertRaises(ValueError):
                self.report([*self.rows[:2], row, *self.rows[3:]])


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


class CaptureComparison(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.before = Path(work.name) / "before"
        self.after = Path(work.name) / "after"
        self.before.mkdir()
        self.after.mkdir()

    @staticmethod
    def png(rows, channels=3, width=2, height=2):
        def chunk(name, data):
            return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))
        header = struct.pack(">IIBBBBB", width, height, 8, 2 if channels == 3 else 6, 0, 0, 0)
        compressed = zlib.compress(bytes(rows))
        return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"sBIT", b"\x08" * channels)
                + chunk(b"IDAT", compressed[:2]) + chunk(b"IDAT", compressed[2:]) + chunk(b"IEND", b""))

    def test_png_filters(self):
        # Two pixels per scanline. The Paeth row uses above, corner and left in turn.
        first = [0, 10, 120, 30, 50, 5, 220]
        rows = [[0, 5, 240, 230, 35, 200, 30], [1, 5, 240, 230, 30, 216, 56],
                [2, 251, 120, 200, 241, 195, 66], [3, 0, 180, 215, 8, 78, 61],
                [4, 251, 120, 200, 241, 80, 56]]
        a, b = self.before / "a.png", self.after / "b.png"
        a.write_bytes(self.png(first + rows[0]))
        for row in rows:
            b.write_bytes(self.png(first + row))
            self.assertEqual(compare_frames(a, b)["status"], "exact")

    def test_one_pixel_between_matching_frames(self):
        seq = [0] * 18
        for name in ("001.png", "002.png", "003.png"):
            for root in (self.before, self.after):
                (root / name).write_bytes(self.png(seq, 4))
        seq[-1] = 1  # A single level of alpha in one pixel of one frame.
        (self.after / "002.png").write_bytes(self.png(seq, 4))
        result = compare_frames(self.before, self.after, (1, 1, 1, 1))
        self.assertEqual((result["status"], result["changedFrames"], result["frameCount"]), ("failed", 1, 3))
        row = result["frames"][1]
        self.assertEqual((row["frame"], row["changedPixels"], row["maxAbs"]), ("002.png", 1, 1))
        self.assertEqual(row["boundsInclusive"], [1, 1, 1, 1])
        self.assertEqual((row["meanAbs"], row["region"]["meanAbs"]), (1 / 16, 1 / 4))
        outside = compare_frames(self.before, self.after, (0, 0, 1, 1))
        self.assertEqual(outside["status"], "failed")
        self.assertEqual(outside["frames"][1]["region"]["changedPixels"], 0)

    def test_invalid_inputs(self):
        with self.assertRaises(ValueError):
            compare_frames(self.before, self.after)
        a, b = self.before / "frame1.png", self.after / "frame2.png"
        good = self.png([0] * 14)
        a.write_bytes(good)
        b.write_bytes(good)
        with self.assertRaises(ValueError):
            compare_frames(self.before, self.after)
        with self.assertRaises(ValueError):
            compare_frames(a, b, (1, 1, 2, 2))
        for bad in (good[:-1], good + b"!", good[:-1] + bytes([good[-1] ^ 1]),
                    self.png([0] * 13), self.png([0] * 15), self.png([5] + [0] * 13)):
            a.write_bytes(bad)
            b.write_bytes(bad)
            with self.assertRaises(ValueError):
                compare_frames(a, b)
        a.write_bytes(good)
        for mismatch in (self.png([0] * 18, 4), self.png([0] * 7, height=1)):
            b.write_bytes(mismatch)
            with self.assertRaises(ValueError):
                compare_frames(a, b)


if __name__ == "__main__":
    unittest.main()
