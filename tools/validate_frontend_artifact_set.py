#!/usr/bin/env python3
"""Validate current private front-end artifacts without inventing a join.

The current phase-v2 fragment embeds a capture-domain value and a runtime
configuration digest.  Scene-v1 embeds only the runtime configuration digest,
and the sanitized front-end trace-v1 embeds neither value.  This tool therefore
validates all three artifacts independently, compares only the one consistency
value actually shared by phase and scene, and always reports that a capture,
frame, and draw join is unavailable under the current contracts.

If phase and scene disagree on that runtime configuration digest the set is
rejected (exit 1, fixed diagnostic, no output written); it is never reported
as validated.  The CLI exits 2 on validation success because the contracts
cannot join the artifacts (exit 0 is used only for ``-h``/``--help``).

Input digests are consistency guards, not authentication or immutability proof.
Detailed values are emitted only through an explicitly selected ignored private
output.  The public report contains fixed categorical values only.
"""

from __future__ import annotations

import hashlib
import importlib.util
import json
import os
import stat
import sys
from collections.abc import Sequence
from dataclasses import dataclass, fields, replace
from pathlib import Path
from types import ModuleType
from typing import BinaryIO, Final, TextIO


PUBLIC_REPORT_SCHEMA: Final = (
    "openomega-public-frontend-artifact-set-preflight-v1"
)
PRIVATE_REPORT_SCHEMA: Final = (
    "openomega-private-frontend-artifact-set-preflight-v1"
)
TERMINAL_OUTCOME: Final = "ArtifactSetValidatedButUnjoined"
CAPTURE_JOIN: Final = "UnavailableMissingArtifactFields"
FRAME_JOIN: Final = "UnavailableNoSharedDomain"
DRAW_JOIN: Final = "UnavailableNoSharedIdentity"

MAX_PHASE_BYTES: Final = 4 * 1024 * 1024
MAX_SCENE_BYTES: Final = 16 * 1024 * 1024
MAX_FRONTEND_BYTES: Final = 4 * 1024 * 1024
MAX_TOTAL_INPUT_BYTES: Final = 24 * 1024 * 1024
MAX_STRING_BYTES: Final = 4 * 1024
MAX_PUBLIC_OUTPUT_BYTES: Final = 4 * 1024
MAX_PRIVATE_OUTPUT_BYTES: Final = 32 * 1024
MAX_CLI_ARGUMENTS: Final = 40
MAX_CLI_ARGUMENT_BYTES: Final = 32 * 1024
_READ_CHUNK_BYTES: Final = 64 * 1024

HARD_LIMITS: Final[dict[str, int]] = {
    "phase_bytes": MAX_PHASE_BYTES,
    "scene_bytes": MAX_SCENE_BYTES,
    "frontend_bytes": MAX_FRONTEND_BYTES,
    "total_input_bytes": MAX_TOTAL_INPUT_BYTES,
    "string_bytes": MAX_STRING_BYTES,
    "public_output_bytes": MAX_PUBLIC_OUTPUT_BYTES,
    "private_output_bytes": MAX_PRIVATE_OUTPUT_BYTES,
}

_IGNORED_PRIVATE_ROOTS: Final = ("private", "runtime", "analysis/output")
_TOOLS_ROOT: Final = Path(__file__).resolve().parent
_REPOSITORY_ROOT: Final = _TOOLS_ROOT.parent
_FILE_ATTRIBUTE_REPARSE_POINT: Final = 0x0400


class ArtifactSetValidationError(ValueError):
    """The selected artifacts cannot be validated safely."""


class RuntimeConfigurationMismatchError(ArtifactSetValidationError):
    """Phase and scene artifacts embed different runtime configuration digests.

    The only value the current contracts let phase and scene share disagrees,
    so the set is not one consistent capture.  This is a rejection, never a
    "validated" outcome.
    """


def _fail(message: str) -> ArtifactSetValidationError:
    return ArtifactSetValidationError(message)


def _load_sibling(module_name: str, filename: str) -> ModuleType:
    qualified_name = f"_openomega_artifact_set_{module_name}"
    existing = sys.modules.get(qualified_name)
    if existing is not None:
        return existing
    specification = importlib.util.spec_from_file_location(
        qualified_name, _TOOLS_ROOT / filename
    )
    if specification is None or specification.loader is None:
        raise _fail("an artifact validator is unavailable")
    module = importlib.util.module_from_spec(specification)
    sys.modules[qualified_name] = module
    try:
        specification.loader.exec_module(module)
    except Exception:
        sys.modules.pop(qualified_name, None)
        raise
    return module


_PHASE = _load_sibling("phase", "assemble_frontend_phase.py")
_SCENE = _load_sibling("scene", "assemble_scene_fragment.py")
_FRONTEND = _load_sibling("frontend", "validate_frontend_trace.py")


@dataclass(frozen=True, slots=True)
class ArtifactSetLimits:
    """Caller-tightenable limits beneath immutable hard ceilings."""

    phase_bytes: int = MAX_PHASE_BYTES
    scene_bytes: int = MAX_SCENE_BYTES
    frontend_bytes: int = MAX_FRONTEND_BYTES
    total_input_bytes: int = MAX_TOTAL_INPUT_BYTES
    string_bytes: int = MAX_STRING_BYTES
    public_output_bytes: int = MAX_PUBLIC_OUTPUT_BYTES
    private_output_bytes: int = MAX_PRIVATE_OUTPUT_BYTES

    def __post_init__(self) -> None:
        for item in fields(self):
            value = getattr(self, item.name)
            if type(value) is not int or value < 0 or value > HARD_LIMITS[item.name]:
                raise _fail("a caller artifact-set limit is invalid")


DEFAULT_LIMITS: Final = ArtifactSetLimits()


@dataclass(frozen=True, slots=True)
class OwnedSnapshot:
    payload: bytes
    consistency_sha256: str
    byte_count: int


@dataclass(frozen=True, slots=True)
class ValidatedArtifactSet:
    phase_snapshot: OwnedSnapshot
    scene_snapshot: OwnedSnapshot
    frontend_snapshot: OwnedSnapshot
    phase_model: object
    scene_model: object
    frontend_document: dict[str, object]

    @property
    def runtime_configuration_consistency(self) -> str:
        return (
            "Matched"
            if self.phase_model.runtime_config_digest
            == self.scene_model.runtime_config_digest
            else "Mismatch"
        )

    @property
    def phase_capture_completeness(self) -> str:
        return (
            "Complete"
            if self.phase_model.terminal_capture_complete
            else "Incomplete"
        )

    @property
    def ordering_evidence(self) -> str:
        return (
            "ContractUpgradeRequired"
            if self.phase_model.terminal_capture_complete
            else "IncompleteCapture"
        )


@dataclass(frozen=True, slots=True)
class _CliOptions:
    private_input_root: str
    phase: str
    phase_sha256: str
    scene: str
    scene_sha256: str
    frontend: str
    frontend_sha256: str
    public_output: str
    private_output: str | None
    limits: ArtifactSetLimits


def _validate_expected_sha256(value: str) -> str:
    if (
        type(value) is not str
        or len(value) != 64
        or any(character not in "0123456789abcdefABCDEF" for character in value)
    ):
        raise _fail("an expected consistency digest is malformed")
    return value.lower()


def _is_reparse(stat_result: os.stat_result) -> bool:
    attributes = getattr(stat_result, "st_file_attributes", 0)
    return bool(attributes & _FILE_ATTRIBUTE_REPARSE_POINT)


def _absolute_path(path: str) -> Path:
    if type(path) is not str or not path:
        raise _fail("a selected path is invalid")
    return Path(os.path.abspath(path))


def _walk_no_reparse(path: Path) -> os.stat_result:
    parts = path.parts
    if not parts:
        raise _fail("a selected path is invalid")
    current = Path(parts[0])
    try:
        result = os.lstat(current)
    except OSError:
        raise _fail("a selected path cannot be inspected") from None
    if stat.S_ISLNK(result.st_mode) or _is_reparse(result):
        raise _fail("a selected path traverses a link or reparse point")
    for component in parts[1:]:
        current /= component
        try:
            result = os.lstat(current)
        except OSError:
            raise _fail("a selected path cannot be inspected") from None
        if stat.S_ISLNK(result.st_mode) or _is_reparse(result):
            raise _fail("a selected path traverses a link or reparse point")
    return result


def _path_is_within(path: Path, root: Path) -> bool:
    try:
        common = os.path.commonpath(
            (os.path.normcase(str(path)), os.path.normcase(str(root)))
        )
    except ValueError:
        return False
    return common == os.path.normcase(str(root))


def _admit_private_input(path: str, private_input_root: str) -> Path:
    root = _absolute_path(private_input_root)
    selected = _absolute_path(path)
    root_stat = _walk_no_reparse(root)
    if not stat.S_ISDIR(root_stat.st_mode):
        raise _fail("the selected private input root is not a directory")
    if selected == root or not _path_is_within(selected, root):
        raise _fail("a selected input is outside the explicit private root")
    selected_stat = _walk_no_reparse(selected)
    if not stat.S_ISREG(selected_stat.st_mode):
        raise _fail("a selected private input is not a regular file")
    return selected


def _stat_signature(value: os.stat_result) -> tuple[int, int, int, int, int, int]:
    # ``st_ctime_ns`` is the creation time from ``os.lstat`` but the change time
    # from ``os.fstat`` on Windows, so the two never agree for a healthy file.
    # Comparing it there rejects every valid input; use a constant instead.
    change_time = 0 if os.name == "nt" else value.st_ctime_ns
    return (
        value.st_dev,
        value.st_ino,
        stat.S_IFMT(value.st_mode),
        value.st_size,
        value.st_mtime_ns,
        change_time,
    )


def _stream_signature(stream: BinaryIO) -> tuple[int, int, int, int, int, int]:
    return _stat_signature(os.fstat(stream.fileno()))


def _read_owned_snapshot(
    path: str,
    *,
    private_input_root: str,
    maximum_bytes: int,
    expected_sha256: str,
) -> OwnedSnapshot:
    expected = _validate_expected_sha256(expected_sha256)
    selected = _admit_private_input(path, private_input_root)
    try:
        before_path = os.lstat(selected)
    except OSError:
        raise _fail("a selected artifact cannot be inspected") from None
    if before_path.st_size > maximum_bytes:
        raise _fail("a selected artifact exceeds its caller byte capacity")

    try:
        with open(selected, "rb") as stream:
            opened = _stream_signature(stream)
            if _stat_signature(before_path) != opened or not stat.S_ISREG(opened[2]):
                raise _fail("a selected artifact changed before its consistency read")
            remaining = before_path.st_size
            output = bytearray()
            digest = hashlib.sha256()
            while remaining:
                chunk = stream.read(min(_READ_CHUNK_BYTES, remaining))
                if not chunk:
                    raise _fail("a selected artifact changed during its consistency read")
                output.extend(chunk)
                digest.update(chunk)
                remaining -= len(chunk)
            if stream.read(1):
                raise _fail("a selected artifact grew during its consistency read")
            after_handle = _stream_signature(stream)
    except OSError:
        raise _fail("a selected artifact could not be read safely") from None

    _walk_no_reparse(selected)
    try:
        after_path = os.lstat(selected)
    except OSError:
        raise _fail("a selected artifact changed during its consistency read") from None
    if (
        _stat_signature(before_path) != after_handle
        or _stat_signature(before_path) != _stat_signature(after_path)
    ):
        raise _fail("a selected artifact changed during its consistency read")
    actual = digest.hexdigest()
    if actual != expected:
        raise _fail("a selected artifact does not match its expected consistency digest")
    return OwnedSnapshot(bytes(output), actual, len(output))


def validate_artifact_set(
    phase_raw: bytes,
    scene_raw: bytes,
    frontend_raw: bytes,
) -> tuple[object, object, dict[str, object]]:
    """Validate all current artifact contracts without claiming a relationship."""

    phase_model = _PHASE.parse_phase_fragment(phase_raw)
    scene_model = _SCENE.parse_scene_fragment(scene_raw)
    frontend_document = _FRONTEND.parse_and_validate_trace(frontend_raw)
    if phase_model.runtime_config_digest != scene_model.runtime_config_digest:
        raise RuntimeConfigurationMismatchError(
            "phase and scene runtime configurations do not match"
        )
    return phase_model, scene_model, frontend_document


def validate_artifact_set_paths(
    *,
    private_input_root: str,
    phase_path: str,
    phase_sha256: str,
    scene_path: str,
    scene_sha256: str,
    frontend_path: str,
    frontend_sha256: str,
    limits: ArtifactSetLimits = DEFAULT_LIMITS,
) -> ValidatedArtifactSet:
    """Read immutable owned snapshots, validate each, and preserve non-join."""

    remaining = limits.total_input_bytes
    phase_snapshot = _read_owned_snapshot(
        phase_path,
        private_input_root=private_input_root,
        maximum_bytes=min(limits.phase_bytes, remaining),
        expected_sha256=phase_sha256,
    )
    remaining -= phase_snapshot.byte_count
    scene_snapshot = _read_owned_snapshot(
        scene_path,
        private_input_root=private_input_root,
        maximum_bytes=min(limits.scene_bytes, remaining),
        expected_sha256=scene_sha256,
    )
    remaining -= scene_snapshot.byte_count
    frontend_snapshot = _read_owned_snapshot(
        frontend_path,
        private_input_root=private_input_root,
        maximum_bytes=min(limits.frontend_bytes, remaining),
        expected_sha256=frontend_sha256,
    )

    phase_model, scene_model, frontend_document = validate_artifact_set(
        phase_snapshot.payload,
        scene_snapshot.payload,
        frontend_snapshot.payload,
    )
    return ValidatedArtifactSet(
        phase_snapshot=phase_snapshot,
        scene_snapshot=scene_snapshot,
        frontend_snapshot=frontend_snapshot,
        phase_model=phase_model,
        scene_model=scene_model,
        frontend_document=frontend_document,
    )


def _canonical_json_bytes(document: object, byte_limit: int) -> bytes:
    try:
        payload = (
            json.dumps(
                document,
                ensure_ascii=True,
                allow_nan=False,
                separators=(",", ":"),
                sort_keys=False,
            ).encode("ascii")
            + b"\n"
        )
    except (TypeError, ValueError, UnicodeError) as error:
        raise _fail("an artifact-set report cannot be encoded") from error
    if len(payload) > byte_limit:
        raise _fail("an artifact-set report exceeds its caller byte capacity")
    return payload


def public_report_document(model: ValidatedArtifactSet) -> dict[str, object]:
    return {
        "schema": PUBLIC_REPORT_SCHEMA,
        "terminal_outcome": TERMINAL_OUTCOME,
        "artifact_validation": [
            {"role": "phase", "outcome": "Validated"},
            {"role": "scene", "outcome": "Validated"},
            {"role": "frontend", "outcome": "Validated"},
        ],
        "phase_capture_completeness": model.phase_capture_completeness,
        "runtime_configuration_consistency": (
            model.runtime_configuration_consistency
        ),
        "capture_join": CAPTURE_JOIN,
        "frame_join": FRAME_JOIN,
        "draw_join": DRAW_JOIN,
        "ordering_evidence": model.ordering_evidence,
    }


def private_report_document(model: ValidatedArtifactSet) -> dict[str, object]:
    phase = model.phase_model
    scene = model.scene_model
    frontend_reports = model.frontend_document["reports"]
    return {
        "schema": PRIVATE_REPORT_SCHEMA,
        "terminal_outcome": TERMINAL_OUTCOME,
        "consistency_values_are_authentication": False,
        "artifacts": [
            {
                "role": "phase",
                "contract": "OMEGAFRPHASE0002",
                "byte_count": model.phase_snapshot.byte_count,
                "consistency_sha256": model.phase_snapshot.consistency_sha256,
                "capture_domain": phase.capture_domain.hex(),
                "runtime_config_digest": phase.runtime_config_digest.hex(),
                "terminal_capture_complete": phase.terminal_capture_complete,
                "frame_count": phase.frame_count,
                "site_count": len(phase.sites),
                "invocation_count": len(phase.invocations),
                "event_count": len(phase.events),
                "submission_count": len(phase.submissions),
                "draw_count": len(phase.draws),
                "membership_count": len(phase.memberships),
            },
            {
                "role": "scene",
                "contract": "OMEGASCNPART0001",
                "byte_count": model.scene_snapshot.byte_count,
                "consistency_sha256": model.scene_snapshot.consistency_sha256,
                "capture_domain": "UnavailableMissingArtifactField",
                "runtime_config_digest": scene.runtime_config_digest.hex(),
                "camera_component_count": scene.camera_component_count,
                "complete_camera_frame_count": len(
                    scene.complete_camera_frames
                ),
            },
            {
                "role": "frontend",
                "contract": "omega-frontend-trace-v1",
                "byte_count": model.frontend_snapshot.byte_count,
                "consistency_sha256": (
                    model.frontend_snapshot.consistency_sha256
                ),
                "capture_domain": "UnavailableMissingArtifactField",
                "runtime_config_digest": "UnavailableMissingArtifactField",
                "report_count": len(frontend_reports),
            },
        ],
        "runtime_configuration_consistency": (
            model.runtime_configuration_consistency
        ),
        "capture_join": CAPTURE_JOIN,
        "frame_join": FRAME_JOIN,
        "draw_join": DRAW_JOIN,
        "ordering_evidence": model.ordering_evidence,
    }


def encode_public_report(
    model: ValidatedArtifactSet,
    *,
    limits: ArtifactSetLimits = DEFAULT_LIMITS,
) -> bytes:
    return _canonical_json_bytes(
        public_report_document(model), limits.public_output_bytes
    )


def encode_private_report(
    model: ValidatedArtifactSet,
    *,
    limits: ArtifactSetLimits = DEFAULT_LIMITS,
) -> bytes:
    return _canonical_json_bytes(
        private_report_document(model), limits.private_output_bytes
    )


def _apply_limit(
    limits: ArtifactSetLimits, specification: str
) -> ArtifactSetLimits:
    if "=" not in specification:
        raise _fail("CLI limit is malformed")
    name, value_text = specification.split("=", 1)
    if (
        name not in HARD_LIMITS
        or not value_text.isascii()
        or not value_text.isdecimal()
    ):
        raise _fail("CLI limit is malformed")
    return replace(limits, **{name: int(value_text, 10)})


def _parse_cli(args: Sequence[str]) -> _CliOptions:
    if (
        len(args) > MAX_CLI_ARGUMENTS
        or sum(len(argument.encode("utf-8")) for argument in args)
        > MAX_CLI_ARGUMENT_BYTES
    ):
        raise _fail("CLI arguments exceed fixed capacities")

    option_names = {
        "--private-input-root": "private_input_root",
        "--phase": "phase",
        "--phase-sha256": "phase_sha256",
        "--scene": "scene",
        "--scene-sha256": "scene_sha256",
        "--frontend": "frontend",
        "--frontend-sha256": "frontend_sha256",
        "--public-output": "public_output",
        "--private-output": "private_output",
    }
    values: dict[str, str] = {}
    limits = DEFAULT_LIMITS
    limit_names: set[str] = set()
    index = 0
    while index < len(args):
        argument = args[index]
        if argument == "--limit":
            index += 1
            if index >= len(args):
                raise _fail("CLI option is missing its value")
            specification = args[index]
            name = specification.split("=", 1)[0]
            if name in limit_names:
                raise _fail("CLI limit was repeated")
            limits = _apply_limit(limits, specification)
            limit_names.add(name)
        elif argument in option_names:
            index += 1
            if index >= len(args):
                raise _fail("CLI option is missing its value")
            name = option_names[argument]
            if name in values:
                raise _fail("CLI option was repeated")
            values[name] = args[index]
        else:
            raise _fail("CLI option is unsupported")
        index += 1

    required = (
        "private_input_root",
        "phase",
        "phase_sha256",
        "scene",
        "scene_sha256",
        "frontend",
        "frontend_sha256",
        "public_output",
    )
    if any(not values.get(name) for name in required):
        raise _fail("required CLI options are missing")
    if any(
        len(value.encode("utf-8")) > limits.string_bytes
        for value in values.values()
    ):
        raise _fail("a CLI string exceeds the caller byte capacity")
    return _CliOptions(
        private_input_root=values["private_input_root"],
        phase=values["phase"],
        phase_sha256=values["phase_sha256"],
        scene=values["scene"],
        scene_sha256=values["scene_sha256"],
        frontend=values["frontend"],
        frontend_sha256=values["frontend_sha256"],
        public_output=values["public_output"],
        private_output=values.get("private_output"),
        limits=limits,
    )


def _validate_private_output_path(path: str) -> Path:
    selected = _absolute_path(path)
    try:
        relative = selected.relative_to(_REPOSITORY_ROOT)
    except ValueError:
        raise _fail(
            "private output is outside a recognized repository-private root"
        ) from None
    posix = relative.as_posix()
    # The output must be strictly inside an ignored directory.  A file that is
    # itself named like a root (for example ``private``) is not matched by the
    # directory-only ignore rules and would be a trackable path.
    if not any(posix.startswith(root + "/") for root in _IGNORED_PRIVATE_ROOTS):
        raise _fail(
            "private output is outside a recognized repository-private root"
        )
    _require_safe_output_parent(selected)
    return selected


def _require_safe_output_parent(selected: Path) -> None:
    parent_stat = _walk_no_reparse(selected.parent)
    if not stat.S_ISDIR(parent_stat.st_mode):
        raise _fail("an output parent is not a directory")


def _write_new_file(path: str | Path, payload: bytes) -> None:
    with open(path, "xb") as stream:
        view = memoryview(payload)
        written = 0
        while written < len(view):
            count = stream.write(view[written:])
            if count is None or count <= 0:
                raise OSError("short artifact-set report write")
            written += count
        if written != len(payload):
            raise OSError("short artifact-set report write")
        stream.flush()


def _write_ascii_line(stream: TextIO, value: str) -> None:
    payload = value.encode("ascii") + b"\n"
    binary = getattr(stream, "buffer", None)
    if binary is not None:
        binary.write(payload)
    else:
        stream.write(payload.decode("ascii"))


def main(argv: Sequence[str] | None = None) -> int:
    """CLI entry point with fixed identity-free diagnostics."""

    args = list(sys.argv[1:] if argv is None else argv)
    if args in (["-h"], ["--help"]):
        _write_ascii_line(
            sys.stdout,
            "usage: validate_frontend_artifact_set.py "
            "--private-input-root ROOT "
            "--phase FILE --phase-sha256 HEX "
            "--scene FILE --scene-sha256 HEX "
            "--frontend FILE --frontend-sha256 HEX "
            "--public-output FILE [--private-output FILE] "
            "[--limit NAME=VALUE]",
        )
        return 0

    try:
        options = _parse_cli(args)
        public_output = _absolute_path(options.public_output)
        # Validate every output location before any input is read or any
        # output is created, so a bad public path cannot strand a private file.
        _require_safe_output_parent(public_output)
        private_output = (
            _validate_private_output_path(options.private_output)
            if options.private_output is not None
            else None
        )
        if (
            private_output is not None
            and os.path.normcase(str(private_output))
            == os.path.normcase(str(public_output))
        ):
            raise _fail("public and private outputs must be distinct")
        model = validate_artifact_set_paths(
            private_input_root=options.private_input_root,
            phase_path=options.phase,
            phase_sha256=options.phase_sha256,
            scene_path=options.scene,
            scene_sha256=options.scene_sha256,
            frontend_path=options.frontend,
            frontend_sha256=options.frontend_sha256,
            limits=options.limits,
        )
        public_payload = encode_public_report(model, limits=options.limits)
        private_payload = (
            encode_private_report(model, limits=options.limits)
            if private_output is not None
            else None
        )
        # Private detail is written first: a failed private write must never be
        # followed by a public "validated" report.  Failed exclusive outputs are
        # left in place rather than deleted by pathname, which would race a
        # replacement (same policy as the sibling assemblers).
        if private_output is not None and private_payload is not None:
            _require_safe_output_parent(private_output)
            _write_new_file(private_output, private_payload)
        _require_safe_output_parent(public_output)
        _write_new_file(public_output, public_payload)
    except RuntimeConfigurationMismatchError:
        _write_ascii_line(
            sys.stderr,
            "Front-end artifact-set runtime configurations do not match.",
        )
        return 1
    except Exception:
        _write_ascii_line(
            sys.stderr, "Front-end artifact-set validation failed."
        )
        return 1

    _write_ascii_line(
        sys.stderr,
        "Front-end artifacts validated but current contracts cannot join them.",
    )
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
