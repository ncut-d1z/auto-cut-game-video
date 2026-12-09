#!/usr/bin/env python3
"""Independently verify real acgv_bench probe-decode artifacts.

This development-only verifier reads fixture authoring truth, hashes the actual
inputs, and recomputes counters, sample aggregates and repeat statistics. It
does not execute substitute decoding, manufacture samples, or establish a
performance/Windows acceptance result. The application has no Python runtime
dependency. Optional --report output uses exclusive creation.
"""

from __future__ import annotations

import argparse
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import re
import stat
import statistics
import sys
from typing import Any


GEOMETRIES = {"R02": (1280, 720), "R05": (1920, 1080), "R07": (2560, 1440),
              "R10": (3840, 2160), "R14": (1001, 777)}
U64 = re.compile(r"0|[1-9][0-9]*")
I64 = re.compile(r"0|-?[1-9][0-9]*")
SHA256 = re.compile(r"[0-9a-f]{64}")
METRICS = ("userCpuNanoseconds", "kernelCpuNanoseconds", "workingSetBytes",
           "peakWorkingSetBytes", "privateBytes")


class VerificationError(Exception):
    pass


class Audit:
    def __init__(self) -> None:
        self.checks = 0

    def require(self, condition: bool, message: str) -> None:
        self.checks += 1
        if not condition:
            raise VerificationError(message)

    def integer(self, value: Any, where: str, minimum: int = 0) -> int:
        self.require(type(value) is int and value >= minimum, f"{where}: expected integer >= {minimum}")
        return value

    def u64(self, value: Any, where: str, nullable: bool = False) -> int | None:
        if nullable and value is None:
            return None
        self.require(type(value) is str and U64.fullmatch(value) is not None,
                     f"{where}: expected canonical unsigned decimal string")
        parsed = int(value)
        self.require(parsed <= (1 << 64) - 1, f"{where}: unsigned 64-bit range exceeded")
        return parsed

    def i64(self, value: Any, where: str) -> int:
        self.require(type(value) is str and I64.fullmatch(value) is not None,
                     f"{where}: expected canonical signed decimal string")
        parsed = int(value)
        self.require(-(1 << 63) <= parsed <= (1 << 63) - 1, f"{where}: signed 64-bit range exceeded")
        return parsed

    def count(self, value: Any, where: str) -> int:
        # Sample indexes/counts and summary counts are uint32 JSON integers.
        result = self.integer(value, where)
        self.require(result <= (1 << 32) - 1, f"{where}: unsigned 32-bit range exceeded")
        return result

    def number(self, value: Any, where: str, positive: bool = False) -> float:
        self.require(type(value) in (int, float), f"{where}: expected a JSON number")
        parsed = float(value)
        self.require(math.isfinite(parsed) and (parsed > 0 if positive else parsed >= 0),
                     f"{where}: expected finite {'positive' if positive else 'nonnegative'} value")
        return parsed

    def close(self, actual: Any, expected: float | None, where: str, nullable: bool = False) -> None:
        if nullable and expected is None:
            self.require(actual is None, f"{where}: unavailable result must be null")
            return
        parsed = self.number(actual, where)
        self.require(math.isclose(parsed, expected, rel_tol=1e-10, abs_tol=1e-12),
                     f"{where}: {parsed!r} differs from independently calculated {expected!r}")


def unique_object(items: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in items:
        if key in result:
            raise VerificationError(f"Duplicate JSON key: {key}")
        result[key] = value
    return result


def reject_constant(value: str) -> None:
    raise VerificationError(f"Non-finite JSON constant: {value}")


def parse_json(text: str, where: Path) -> Any:
    try:
        return json.loads(text, object_pairs_hook=unique_object, parse_constant=reject_constant)
    except (ValueError, VerificationError) as error:
        raise VerificationError(f"{where}: {error}") from error


def read_json(path: Path) -> dict[str, Any]:
    result = parse_json(path.read_text(encoding="utf-8"), path)
    if type(result) is not dict:
        raise VerificationError(f"{path}: JSON object required")
    return result


def read_jsonl(path: Path) -> list[dict[str, Any]]:
    result = []
    with path.open(encoding="utf-8") as source:
        for line_number, line in enumerate(source, 1):
            row = parse_json(line, path)
            if type(row) is not dict:
                raise VerificationError(f"{path}:{line_number}: JSON object required")
            result.append(row)
    return result


def file_hash(path: Path) -> str:
    digest = hashlib.sha256()
    # Nonblocking open prevents a replaced POSIX FIFO from hanging this
    # development verifier. Authenticate the opened descriptor as an ordinary
    # file, rather than relying solely on a path check before open.
    descriptor = os.open(path, os.O_RDONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NONBLOCK", 0))
    with os.fdopen(descriptor, "rb") as source:
        before = os.fstat(source.fileno())
        if not stat.S_ISREG(before.st_mode):
            raise VerificationError(f"{path}: source hash requires an ordinary file")
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
        after = os.fstat(source.fileno())
        current = path.stat()
        key = lambda value: (value.st_dev, value.st_ino, value.st_size, value.st_mtime_ns)
        if key(before) != key(after) or key(before) != key(current):
            raise VerificationError(f"{path}: source identity/size/time changed while hashing")
    return digest.hexdigest()


def time_value(audit: Audit, value: dict[str, Any], where: str) -> Fraction:
    ticks = audit.i64(value["ticks"], where + ".ticks")
    base = value["timeBase"]
    numerator = audit.integer(base["num"], where + ".timeBase.num", 1)
    denominator = audit.integer(base["den"], where + ".timeBase.den", 1)
    return Fraction(ticks * numerator, denominator)


def validate_resources(audit: Audit, directory: Path, run: dict[str, Any]) -> dict[str, Any]:
    run_id = run["run"]["id"]
    resources = run["resources"]
    for field in ("endpointSnapshotsAvailable", "rawFileComplete"):
        if field in resources:
            audit.require(resources[field] is True, f"{run_id}: {field} is not confirmed")
    name = resources["rawFile"]
    audit.require(name == run_id + ".resources.jsonl", f"{run_id}: unexpected raw sample file")
    samples = read_jsonl(directory / name)
    audit.require(len(samples) >= 2, f"{run_id}: begin and end samples are required")
    audit.require(audit.count(resources["sampleCount"], run_id + ".sampleCount") == len(samples),
                  f"{run_id}: sample count differs from raw rows")
    periodic = 0
    prior_end = 0
    previous_cpu: dict[str, int] = {}
    normalized = []
    for index, row in enumerate(samples):
        label = f"{run_id}.samples[{index}]"
        audit.require(row["runId"] == run_id and audit.count(row["index"], label + ".index") == index,
                      f"{label}: run identity/index mismatch")
        expected_kind = "begin" if index == 0 else "end" if index + 1 == len(samples) else "periodic"
        audit.require(row["kind"] == expected_kind, f"{label}: unexpected sample kind/order")
        periodic += row["kind"] == "periodic"
        begin = audit.u64(row["collectionBeginOffsetNs"], label + ".collectionBeginOffsetNs")
        end = audit.u64(row["collectionEndOffsetNs"], label + ".collectionEndOffsetNs")
        midpoint = audit.u64(row["midpointOffsetNs"], label + ".midpointOffsetNs")
        audit.require(prior_end <= begin <= end, f"{label}: sample collection ranges are reversed/overlapping")
        audit.require(midpoint == begin + (end - begin) // 2, f"{label}: incorrect integer midpoint")
        prior_end = end
        metric_data = row["metrics"]
        missing = metric_data["missing"]
        audit.require(type(missing) is list, f"{label}: missing metrics must be an array")
        reasons = {}
        for item in missing:
            audit.require(type(item) is dict and type(item.get("metric")) is str
                          and type(item.get("reason")) is str and bool(item["reason"].strip()),
                          f"{label}: missing metric needs a named, nonempty reason")
            audit.require(item.get("value") is None, f"{label}: missing metric must retain a null value")
            audit.require(item["metric"] not in reasons, f"{label}: duplicate missing-metric reason")
            reasons[item["metric"]] = item["reason"]
        metrics = {}
        for metric in METRICS:
            value = audit.u64(metric_data[metric], label + ".metrics." + metric, nullable=True)
            if value is None:
                audit.require(metric in reasons, f"{label}: {metric} is null without a reason")
            else:
                audit.require(metric not in reasons, f"{label}: {metric} has both a value and missing reason")
            metrics[metric] = value
            if metric in ("userCpuNanoseconds", "kernelCpuNanoseconds") and value is not None:
                audit.require(metric not in previous_cpu or value >= previous_cpu[metric],
                              f"{label}: cumulative CPU counter decreased")
                previous_cpu[metric] = value
        normalized.append({"begin": begin, "end": end, "midpoint": midpoint, "metrics": metrics})
    audit.require(audit.count(resources["periodicSampleCount"], run_id + ".periodicSampleCount") == periodic,
                  f"{run_id}: periodic count differs from raw rows")
    working_sets = [row["metrics"]["workingSetBytes"] for row in normalized if row["metrics"]["workingSetBytes"] is not None]
    peak = max(working_sets) if working_sets else None
    recorded_peak = audit.u64(resources["sampledWorkingSetPeakBytes"], run_id + ".sampledWorkingSetPeakBytes", nullable=True)
    audit.require(recorded_peak == peak, f"{run_id}: sampled working-set peak differs from raw samples")
    for metric, peak_field, mean_field, coverage_field in (
            ("workingSetBytes", "sampledWorkingSetPeakBytes", "sampledWorkingSetTimeWeightedMeanBytes", "workingSetCoverageNanoseconds"),
            ("privateBytes", "sampledPrivateBytesPeak", "sampledPrivateBytesTimeWeightedMean", "privateBytesCoverageNanoseconds")):
        observed_values = [row["metrics"][metric] for row in normalized if row["metrics"][metric] is not None]
        expected_peak = max(observed_values) if observed_values else None
        audit.require(audit.u64(resources[peak_field], run_id + "." + peak_field, nullable=True) == expected_peak,
                      f"{run_id}: {peak_field} differs from raw observations")
        integral = Fraction(0)
        covered_ns = 0
        for previous, current in zip(normalized, normalized[1:]):
            previous_value, current_value = previous["metrics"][metric], current["metrics"][metric]
            delta_ns = current["midpoint"] - previous["midpoint"]
            if previous_value is not None and current_value is not None and delta_ns > 0:
                integral += Fraction((previous_value + current_value) * delta_ns, 2)
                covered_ns += delta_ns
        audit.require(audit.u64(resources[coverage_field], run_id + "." + coverage_field) == covered_ns,
                      f"{run_id}: {coverage_field} differs from observed intervals")
        average = float(integral / covered_ns) if covered_ns else None
        audit.close(resources[mean_field], average, run_id + "." + mean_field, nullable=True)
    os_peaks = [row["metrics"]["peakWorkingSetBytes"] for row in normalized if row["metrics"]["peakWorkingSetBytes"] is not None]
    audit.require(audit.u64(resources["osProcessLifetimePeakWorkingSetBytes"], run_id + ".osPeakWorkingSetBytes", nullable=True)
                  == (max(os_peaks) if os_peaks else None), f"{run_id}: OS process-lifetime peak differs from raw records")
    first, last = normalized[0], normalized[-1]
    wall = (last["midpoint"] - first["midpoint"]) / 1e9
    envelope = (last["end"] - first["begin"]) / 1e9
    audit.require(wall > 0, f"{run_id}: measurement wall window must be positive")
    audit.close(run["timing"]["wallSeconds"], wall, run_id + ".wallSeconds")
    audit.close(run["timing"]["instrumentedEnvelopeSeconds"], envelope, run_id + ".instrumentedEnvelopeSeconds")
    cpu = run["cpu"]
    deltas = []
    for raw, field in (("userCpuNanoseconds", "userNanoseconds"), ("kernelCpuNanoseconds", "kernelNanoseconds")):
        start, finish = first["metrics"][raw], last["metrics"][raw]
        delta = finish - start if start is not None and finish is not None else None
        actual = audit.u64(cpu[field], run_id + ".cpu." + field, nullable=True)
        audit.require(actual == delta, f"{run_id}: CPU {field} differs from endpoint counter delta")
        deltas.append(delta)
    total = sum(deltas) if all(value is not None for value in deltas) else None
    audit.require(audit.u64(cpu["totalNanoseconds"], run_id + ".cpu.totalNanoseconds", nullable=True) == total,
                  f"{run_id}: total CPU nanoseconds differ from user+kernel deltas")
    processors = cpu["logicalProcessors"]
    if processors is not None:
        processors = audit.integer(processors, run_id + ".cpu.logicalProcessors", 1)
    if total is None:
        audit.require(cpu["coreEquivalentPercent"] is None and cpu["normalizedPercent"] is None,
                      f"{run_id}: CPU percentages must be null when endpoint deltas are unavailable")
        audit.require(type(cpu["deltaUnavailableReason"]) is str and bool(cpu["deltaUnavailableReason"].strip()),
                      f"{run_id}: unavailable CPU delta needs an explicit reason")
    else:
        audit.require(cpu["deltaUnavailableReason"] is None, f"{run_id}: available CPU delta incorrectly marked unavailable")
        core = total / (wall * 1e9) * 100
        audit.close(cpu["coreEquivalentPercent"], core, run_id + ".cpu.coreEquivalentPercent")
        audit.close(cpu["normalizedPercent"], core / processors if processors else None,
                    run_id + ".cpu.normalizedPercent", nullable=True)
    interval_cpu = []
    for previous, current in zip(normalized, normalized[1:]):
        delta_ns = current["midpoint"] - previous["midpoint"]
        values = [row["metrics"][metric] for row in (previous, current)
                  for metric in ("userCpuNanoseconds", "kernelCpuNanoseconds")]
        if delta_ns > 0 and all(value is not None for value in values):
            cpu_delta = values[2] + values[3] - values[0] - values[1]
            interval_cpu.append(cpu_delta / delta_ns * 100)
    cpu_peak = max(interval_cpu) if interval_cpu else None
    audit.close(resources["sampledCpuCoreEquivalentPeakPercent"], cpu_peak,
                run_id + ".sampledCpuCoreEquivalentPeakPercent", nullable=True)
    audit.close(resources["sampledCpuNormalizedPeakPercent"], cpu_peak / processors if cpu_peak is not None and processors else None,
                run_id + ".sampledCpuNormalizedPeakPercent", nullable=True)
    sample_interval = audit.integer(resources["sampleIntervalMs"], run_id + ".sampleIntervalMs", 1)
    audit.require(resources["noPeriodicSamples"] is (periodic == 0), f"{run_id}: noPeriodicSamples flag is incorrect")
    audit.require(resources["shorterThanSamplingInterval"] is (wall * 1000 < sample_interval),
                  f"{run_id}: shorter-than-sampling-interval flag is incorrect")
    audit.require(sample_interval == run["configuration"]["sampleIntervalMs"], f"{run_id}: sample interval/configuration mismatch")
    return {"samples": len(samples), "periodicSamples": periodic, "wallSeconds": wall,
            "cpuSeconds": total / 1e9 if total is not None else None,
            "sampledWorkingSetPeakBytes": str(peak) if peak is not None else None}


def validate_run(audit: Audit, directory: Path, index: int, warmups: int,
                 fixture: dict[str, Any], source_hash: str, environment: dict[str, Any]) -> dict[str, Any]:
    run_id = f"run-{index:04d}"
    run = read_json(directory / (run_id + ".json"))
    label = fixture["fixtureId"] + "/" + run_id
    audit.require(audit.integer(run["schemaVersion"], label + ".schemaVersion", 1) == 1,
                  label + ": unsupported run schema")
    audit.require(run["inputSha256"] == source_hash, label + ": run input SHA differs from preflight/source bytes")
    audit.require(run["run"]["id"] == run_id and audit.integer(run["run"]["index"], label + ".index") == index,
                  label + ": run identity/index mismatch")
    audit.require(run["run"]["phase"] == ("warmup" if index < warmups else "measured"), label + ": wrong phase")
    for field in ("width", "height", "codec", "pixelFormat"):
        if field in ("width", "height"):
            audit.integer(run["workload"][field], label + ".workload." + field, 1)
        audit.require(run["workload"][field] == fixture[field], label + ": workload " + field + " differs from authoring")
    audit.require(audit.u64(run["counts"]["decodedFrames"], label + ".decodedFrames") == fixture["frameCount"],
                  label + ": actual decoded frame count differs from authoring")
    audit.require(audit.u64(run["counts"]["bgrPixelBytes"], label + ".bgrPixelBytes") == fixture["expectedBgrBytes"],
                  label + ": BGR byte count differs from original dimensions/frame count")
    audit.require(audit.u64(run["counts"]["bgrBufferBytes"], label + ".bgrBufferBytes") >= fixture["expectedBgrBytes"],
                  label + ": actual BGR buffers are smaller than their pixel content")
    for field in ("missingOriginalPtsFrames", "unreliablePtsFrames", "formatEpochChanges"):
        audit.require(audit.u64(run["counts"][field], label + "." + field) == 0,
                      label + ": reliable constant-format fixture reported " + field)
    base = Fraction(fixture["timeBase"]["num"], fixture["timeBase"]["den"])
    for key, expected in (("firstRawPts", fixture["pts"][0]), ("lastRawPts", fixture["pts"][-1])):
        audit.require(time_value(audit, run["counts"][key], label + "." + key) == expected * base,
                      label + ": raw presentation time differs from authoring")
    audit.require(run["outcome"]["status"] == "success" and run["outcome"]["eofVerified"] is True
                  and run["outcome"]["sourceSnapshotMatches"] is True
                  and run["outcome"]["error"] is None, label + ": run lacks successful true EOF/source preservation")
    timing = run["timing"]
    stages = [audit.number(timing[key], label + "." + key) for key in
              ("probeSeconds", "openSeconds", "decodeAndConvertSeconds", "cleanupSeconds")]
    workload = audit.number(timing["workloadWallSeconds"], label + ".workloadWallSeconds", positive=True)
    wall = audit.number(timing["wallSeconds"], label + ".wallSeconds", positive=True)
    audit.require(sum(stages) <= workload + 1e-9 and workload <= wall + 1e-9,
                  label + ": stage/workload/measurement wall intervals are inconsistent")
    decode = audit.number(timing["decodeAndConvertSeconds"], label + ".decodeAndConvertSeconds", positive=True)
    audit.close(run["throughput"]["decodedDisplayFramesPerSecond"], fixture["frameCount"] / decode,
                label + ".decodedDisplayFramesPerSecond")
    audit.require(run["throughput"]["mediaRealtimeFactor"] is None
                  and run["workload"]["verifiedDurationSeconds"] is None
                  and run["workload"]["mediaRealtimeFactor"] is None, label + ": unverified duration cannot establish realtime factor")
    audit.require(run["cpu"]["logicalProcessors"] == environment["logicalProcessors"]
                  and run["cpu"]["processorBasis"] == environment["processorBasis"], label + ": CPU normalization basis differs from environment")
    audit.require(run["configuration"]["backendRequested"] == "CPU"
                  and run["configuration"]["backendEffective"] == "CPU"
                  and run["configuration"]["outputPixelFormat"] == "bgr24", label + ": benchmark workload/backend contract changed")
    for field in ("maxFrameBytes", "maxMetadataBytes", "maxMetadataEntries"):
        audit.u64(run["configuration"][field], label + ".configuration." + field)
    resources = validate_resources(audit, directory, run)
    return {"runId": run_id, "phase": run["run"]["phase"], "decodeAndConvertSeconds": decode, **resources}


def validate_statistics(audit: Audit, values: list[float], recorded: dict[str, Any], where: str) -> dict[str, Any]:
    values = sorted(values)
    audit.require(audit.count(recorded["count"], where + ".count") == len(values), where + ": wrong population size")
    expected = {"min": values[0], "median": statistics.median(values), "max": values[-1],
                "p95": values[math.ceil(0.95 * len(values)) - 1]} if values else dict.fromkeys(("min", "median", "max", "p95"))
    for key, value in expected.items():
        audit.close(recorded[key], value, where + "." + key, nullable=True)
    return expected


def verify(manifest_path: Path, batch_root: Path, warmups: int, repeats: int) -> dict[str, Any]:
    audit = Audit()
    manifest = read_json(manifest_path)
    audit.require(audit.integer(manifest["schemaVersion"], "manifest.schemaVersion", 1) == 1 and manifest["generator"] == "acgv_bench_fixture"
                  and manifest["complete"] is True, "Fixture manifest is not a completed supported authoring manifest")
    frames = audit.integer(manifest["framesPerFixture"], "framesPerFixture", 1)
    audit.require(frames <= 16, "Fixture frame count exceeds the explicitly bounded benchmark author")
    fixtures = manifest["fixtures"]
    audit.require(type(fixtures) is list and len(fixtures) == len(GEOMETRIES), "The five required synthetic fixtures must be present")
    audit.require({fixture["fixtureId"] for fixture in fixtures} == set(GEOMETRIES), "Required fixture IDs differ")
    result = []
    shared_build = None
    for fixture in fixtures:
        identity = fixture["fixtureId"]
        for field in ("width", "height", "frameCount", "expectedBgrBytes", "lastDurationTicks"):
            audit.integer(fixture[field], identity + "." + field, 1)
        for field in ("num", "den"):
            audit.integer(fixture["timeBase"][field], identity + ".timeBase." + field, 1)
        audit.require(type(fixture["pts"]) is list, identity + ": authored PTS must be an array")
        for index, value in enumerate(fixture["pts"]):
            audit.integer(value, f"{identity}.pts[{index}]")
        audit.require((fixture["width"], fixture["height"]) == GEOMETRIES[identity], identity + ": wrong registered dimensions")
        audit.require(fixture["frameCount"] == frames and fixture["pts"] == [40 * i for i in range(frames)]
                      and fixture["timeBase"] == {"num": 1, "den": 1000} and fixture["lastDurationTicks"] == 40,
                      identity + ": authoring frame/time contract differs")
        audit.require(fixture["codec"] == "ffv1" and fixture["pixelFormat"] == "bgr0", identity + ": unexpected fixture codec/pixel format")
        audit.require(fixture["expectedBgrBytes"] == fixture["width"] * fixture["height"] * 3 * frames,
                      identity + ": authoring BGR bytes are inconsistent")
        path = Path(fixture["path"])
        audit.require(not path.is_absolute() and path.name == fixture["path"] and path.suffix == ".mkv",
                      identity + ": fixture path must be a local manifest-relative filename")
        source = manifest_path.parent / path
        source_size = source.stat().st_size
        source_hash = file_hash(source)
        directory = batch_root / identity
        batch = read_json(directory / "batch.json")
        audit.require(audit.integer(batch["schemaVersion"], identity + ".schemaVersion", 1) == 1
                      and batch["command"] == "probe-decode", identity + ": unsupported batch schema/command")
        audit.require(audit.integer(batch["requested"]["warmupRuns"], identity + ".requested.warmupRuns") == warmups
                      and audit.integer(batch["requested"]["measuredRuns"], identity + ".requested.measuredRuns", 1) == repeats,
                      identity + ": requested repetitions differ from verifier expectations")
        audit.require(audit.integer(batch["executed"]["warmupRuns"], identity + ".executed.warmupRuns") == warmups
                      and audit.integer(batch["executed"]["measuredRuns"], identity + ".executed.measuredRuns") == repeats
                      and audit.integer(batch["executed"]["failedRuns"], identity + ".executed.failedRuns") == 0
                      and audit.integer(batch["executed"]["notAttemptedRuns"], identity + ".executed.notAttemptedRuns") == 0,
                      identity + ": missing, failed or unexpected repetitions")
        audit.require(batch["preflight"]["sha256"] == source_hash and batch["postflight"]["sha256"] == source_hash
                      and batch["postflight"]["sourceUnchanged"] is True, identity + ": input SHA/source-preservation mismatch")
        audit.require(audit.u64(batch["preflight"]["fileSizeBytes"], identity + ".fileSizeBytes") == source_size,
                      identity + ": input size mismatch")
        audit.require(batch["outcome"]["status"] == "success" and batch["outcome"]["allRunsCompleted"] is True
                      and batch["outcome"]["error"] is None,
                      identity + ": batch is incomplete or failed")
        build = batch["build"]
        snapshot = build["sourceSnapshotSha256"]
        audit.require(type(snapshot) is str and SHA256.fullmatch(snapshot) is not None,
                      identity + ": exact source snapshot SHA is required")
        audit.require(type(build["gitCommit"]) is str and bool(build["gitCommit"])
                      and type(build["sourceState"]) is str and bool(build["sourceState"]),
                      identity + ": build commit and source state must be explicit")
        build_key = (build["gitCommit"], build["sourceState"], snapshot)
        audit.require(shared_build is None or build_key == shared_build, identity + ": workload matrix mixes build snapshots")
        shared_build = build_key
        environment = batch["environment"]
        audit.require(type(environment) is dict and bool(environment), identity + ": environment record is missing")
        audit.require(type(environment["missing"]) is list, identity + ": environment missing-metric reasons are required")
        environment_missing = {}
        for item in environment["missing"]:
            audit.require(type(item["metric"]) is str and type(item["reason"]) is str and bool(item["reason"].strip()),
                          identity + ": environment missing metric lacks an explanation")
            environment_missing[item["metric"]] = item["reason"]
        for field in ("osName", "osVersion", "architecture", "cpuModel", "logicalProcessors", "totalPhysicalMemoryBytes"):
            if environment[field] is None:
                audit.require(field in environment_missing, identity + ": unavailable environment field lacks reason: " + field)
            elif field == "logicalProcessors":
                audit.integer(environment[field], identity + ".environment.logicalProcessors", 1)
            elif field == "totalPhysicalMemoryBytes":
                audit.u64(environment[field], identity + ".environment.totalPhysicalMemoryBytes")
            else:
                audit.require(type(environment[field]) is str and bool(environment[field]), identity + ": invalid environment field: " + field)
        expected_files = {f"run-{index:04d}.json" for index in range(warmups + repeats)}
        audit.require({p.name for p in directory.glob("run-*.json")} == expected_files,
                      identity + ": run files do not match all requested repetitions")
        expected_resources = {f"run-{index:04d}.resources.jsonl" for index in range(warmups + repeats)}
        audit.require({p.name for p in directory.glob("run-*.resources.jsonl")} == expected_resources,
                      identity + ": raw resources contain missing or unreported repetitions")
        audit.require(batch["runFiles"] == [f"run-{index:04d}.json" for index in range(warmups + repeats)],
                      identity + ": batch run-file inventory differs from completed repetitions")
        runs = [validate_run(audit, directory, index, warmups, fixture, source_hash, environment) for index in range(warmups + repeats)]
        measured = [run for run in runs if run["phase"] == "measured"]
        summary = batch["summary"]
        audit.require(audit.integer(summary["successfulMeasuredRuns"], identity + ".successfulMeasuredRuns") == repeats,
                      identity + ": incorrect successful measured count")
        audit.require(summary["sourceVerificationPassed"] is True and summary["eligibleForComparison"] is True,
                      identity + ": complete/source comparison prerequisites were not satisfied")
        audit.require(summary["p95Method"] == "nearest rank ceil(0.95*n)", identity + ": undocumented P95 method")
        expected = {}
        for field in ("wallSeconds", "decodeAndConvertSeconds", "cpuSeconds"):
            values = [run[field] for run in measured if run[field] is not None]
            expected[field] = validate_statistics(audit, values, summary[field], identity + ".summary." + field)
        audit.require(source.stat().st_size == source_size and file_hash(source) == source_hash,
                      identity + ": input changed while independently verifying evidence")
        result.append({"fixtureId": identity, "sourceSha256": source_hash, "runs": runs,
                       "independentMeasuredStatistics": expected, "nearestRankP95SmallSampleLimit": repeats <= 5})
    return {"status": "success", "scope": "Independent artifact and arithmetic verification; no performance or Windows 11 acceptance",
            "checks": audit.checks, "fixtures": result, "expectedWarmupRuns": warmups, "expectedMeasuredRuns": repeats,
            "build": {"gitCommit": shared_build[0], "sourceState": shared_build[1], "sourceSnapshotSha256": shared_build[2]}}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("--batch-root", required=True, type=Path)
    parser.add_argument("--warmup-runs", type=int, default=1)
    parser.add_argument("--measured-runs", type=int, default=5)
    parser.add_argument("--report", type=Path, help="Optional new report file; existing files are refused")
    args = parser.parse_args()
    if not 0 <= args.warmup_runs <= 10 or not 1 <= args.measured_runs <= 100:
        parser.error("--warmup-runs must be in [0,10] and --measured-runs in [1,100]")
    try:
        result = verify(args.manifest, args.batch_root, args.warmup_runs, args.measured_runs)
        serialized = json.dumps(result, indent=2, allow_nan=False) + "\n"
        if args.report is not None:
            with args.report.open("x", encoding="utf-8") as output:
                output.write(serialized)
        sys.stdout.write(serialized)
        return 0
    except (VerificationError, OSError, UnicodeError, KeyError, TypeError, ValueError, OverflowError) as error:
        sys.stderr.write(f"Benchmark evidence verification failed: {error}\n")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
