from __future__ import annotations

import hashlib
import importlib.util
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import types
import unittest
import uuid
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock


REPOSITORY_ROOT = Path(__file__).resolve().parents[2]
TESTS_ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(REPOSITORY_ROOT))
from tools import validate_frontend_artifact_set as validator  # noqa: E402


def _load_test_module(name: str, filename: str) -> types.ModuleType:
    """Load a sibling test module by path to reuse its synthetic builders."""

    qualified = f"_artifact_set_fixture_{name}"
    existing = sys.modules.get(qualified)
    if existing is not None:
        return existing
    spec = importlib.util.spec_from_file_location(qualified, TESTS_ROOT / filename)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    sys.modules[qualified] = module
    spec.loader.exec_module(module)
    return module


_PHASE_FIXTURES = _load_test_module("phase", "test_assemble_frontend_phase.py")
_SCENE_FIXTURES = _load_test_module("scene", "test_assemble_scene_fragment.py")
_FRONTEND_FIXTURES = _load_test_module("frontend", "test_validate_frontend_trace.py")

_FAIL_LINE = "Front-end artifact-set validation failed.\n"
_MISMATCH_LINE = "Front-end artifact-set runtime configurations do not match.\n"
_UNJOINED_LINE = (
    "Front-end artifacts validated but current contracts cannot join them.\n"
)
_FIXED_STDERR = {_FAIL_LINE, _MISMATCH_LINE, _UNJOINED_LINE}

_PHASE_CAPTURE_DOMAIN = _PHASE_FIXTURES._CAPTURE_DOMAIN
_PHASE_RUNTIME_CONFIG = _PHASE_FIXTURES._RUNTIME_CONFIG
_SCENE_RUNTIME_CONFIG = _SCENE_FIXTURES._TEST_CONFIG_DIGEST


def sha256_hex(payload: bytes) -> str:
    return hashlib.sha256(payload).hexdigest()


def phase_bytes(**keywords: object) -> bytes:
    raw, _offsets = _PHASE_FIXTURES.build_valid_fragment(**keywords)
    return raw


def scene_bytes(**keywords: object) -> bytes:
    # Default to the phase fixture's runtime digest so the pair is consistent.
    keywords.setdefault("digest", _PHASE_RUNTIME_CONFIG)
    raw, _offsets = _SCENE_FIXTURES.build_valid_fragment(**keywords)
    return raw


def frontend_bytes() -> bytes:
    return _FRONTEND_FIXTURES.canonical_bytes(_FRONTEND_FIXTURES.valid_document())


def make_dir_link(link: Path, target: Path) -> None:
    if os.name == "nt":
        completed = subprocess.run(
            ["cmd", "/c", "mklink", "/J", str(link), str(target)],
            capture_output=True,
            check=False,
        )
        if completed.returncode != 0:
            raise AssertionError("cannot create a directory junction")
    else:
        os.symlink(target, link, target_is_directory=True)


def remove_dir_link(link: Path) -> None:
    if os.name == "nt":
        os.rmdir(link)
    else:
        os.unlink(link)


def run_main(args: list[str]) -> tuple[int, str, str]:
    output = io.StringIO()
    errors = io.StringIO()
    with redirect_stdout(output), redirect_stderr(errors):
        code = validator.main(args)
    return code, output.getvalue(), errors.getvalue()


class ArtifactSetCase(unittest.TestCase):
    """Creates a scratch tree under the ignored ``runtime`` root."""

    def setUp(self) -> None:
        runtime = REPOSITORY_ROOT / "runtime"
        created_runtime = not runtime.exists()
        runtime.mkdir(exist_ok=True)
        if created_runtime:
            self.addCleanup(self._remove_empty_runtime, runtime)
        self.scratch = runtime / f"artifact_set_test_{uuid.uuid4().hex}"
        self.scratch.mkdir()
        self.addCleanup(shutil.rmtree, self.scratch, True)
        self.input_root = self.scratch / "in"
        self.input_root.mkdir()
        self.output_root = self.scratch / "out"
        self.output_root.mkdir()

    @staticmethod
    def _remove_empty_runtime(runtime: Path) -> None:
        try:
            runtime.rmdir()
        except OSError:
            pass

    def write_inputs(
        self,
        *,
        phase: bytes | None = None,
        scene: bytes | None = None,
        frontend: bytes | None = None,
    ) -> dict[str, object]:
        phase = phase_bytes() if phase is None else phase
        scene = scene_bytes() if scene is None else scene
        frontend = frontend_bytes() if frontend is None else frontend
        paths = {}
        for name, payload in (
            ("phase", phase),
            ("scene", scene),
            ("frontend", frontend),
        ):
            path = self.input_root / f"{name}.bin"
            path.write_bytes(payload)
            paths[name] = path
            paths[f"{name}_sha256"] = sha256_hex(payload)
        return paths

    def path_kwargs(self, inputs: dict[str, object]) -> dict[str, object]:
        return {
            "private_input_root": str(self.input_root),
            "phase_path": str(inputs["phase"]),
            "phase_sha256": inputs["phase_sha256"],
            "scene_path": str(inputs["scene"]),
            "scene_sha256": inputs["scene_sha256"],
            "frontend_path": str(inputs["frontend"]),
            "frontend_sha256": inputs["frontend_sha256"],
        }

    def cli_args(
        self,
        inputs: dict[str, object],
        *,
        public_output: Path | None = None,
        private_output: Path | None = None,
        extra: tuple[str, ...] = (),
    ) -> list[str]:
        public_output = public_output or self.output_root / "public.json"
        arguments = [
            "--private-input-root",
            str(self.input_root),
            "--phase",
            str(inputs["phase"]),
            "--phase-sha256",
            str(inputs["phase_sha256"]),
            "--scene",
            str(inputs["scene"]),
            "--scene-sha256",
            str(inputs["scene_sha256"]),
            "--frontend",
            str(inputs["frontend"]),
            "--frontend-sha256",
            str(inputs["frontend_sha256"]),
            "--public-output",
            str(public_output),
        ]
        if private_output is not None:
            arguments += ["--private-output", str(private_output)]
        arguments += list(extra)
        return arguments

    def validated(self, **keywords: bytes) -> validator.ValidatedArtifactSet:
        inputs = self.write_inputs(**keywords)
        return validator.validate_artifact_set_paths(**self.path_kwargs(inputs))

    def private_output_path(self, name: str = "private.json") -> Path:
        return self.scratch / name


class HardLimitContractTests(unittest.TestCase):
    def test_hard_limits_are_the_documented_values(self) -> None:
        self.assertEqual(
            validator.HARD_LIMITS,
            {
                "phase_bytes": 4 * 1024 * 1024,
                "scene_bytes": 16 * 1024 * 1024,
                "frontend_bytes": 4 * 1024 * 1024,
                "total_input_bytes": 24 * 1024 * 1024,
                "string_bytes": 4 * 1024,
                "public_output_bytes": 4 * 1024,
                "private_output_bytes": 32 * 1024,
            },
        )
        self.assertEqual(validator.DEFAULT_LIMITS, validator.ArtifactSetLimits())

    def test_ceilings_do_not_exceed_sibling_validator_ceilings(self) -> None:
        # Drift guard: a sibling that tightens its own ceiling must not leave
        # this wrapper admitting bytes the sibling would reject.
        self.assertLessEqual(
            validator.MAX_PHASE_BYTES, validator._PHASE.MAX_FRAGMENT_BYTES
        )
        self.assertLessEqual(
            validator.MAX_SCENE_BYTES, validator._SCENE.MAX_FRAGMENT_BYTES
        )
        self.assertLessEqual(
            validator.MAX_FRONTEND_BYTES, validator._FRONTEND._MAX_REPORT_BYTES
        )
        self.assertEqual(
            validator.MAX_TOTAL_INPUT_BYTES,
            validator.MAX_PHASE_BYTES
            + validator.MAX_SCENE_BYTES
            + validator.MAX_FRONTEND_BYTES,
        )

    def test_sibling_contract_names_match_private_report(self) -> None:
        self.assertEqual(
            validator._PHASE.FRAGMENT_MAGIC, b"OMEGAFRPHASE0002"
        )
        self.assertEqual(validator._SCENE.FRAGMENT_MAGIC, b"OMEGASCNPART0001")
        self.assertEqual(validator._FRONTEND.SCHEMA, "omega-frontend-trace-v1")

    def test_limit_dataclass_rejects_invalid_values(self) -> None:
        for name, ceiling in validator.HARD_LIMITS.items():
            with self.subTest(name=name, case="above ceiling"):
                with self.assertRaises(validator.ArtifactSetValidationError):
                    validator.ArtifactSetLimits(**{name: ceiling + 1})
            with self.subTest(name=name, case="negative"):
                with self.assertRaises(validator.ArtifactSetValidationError):
                    validator.ArtifactSetLimits(**{name: -1})
            with self.subTest(name=name, case="bool"):
                with self.assertRaises(validator.ArtifactSetValidationError):
                    validator.ArtifactSetLimits(**{name: True})
            with self.subTest(name=name, case="float"):
                with self.assertRaises(validator.ArtifactSetValidationError):
                    validator.ArtifactSetLimits(**{name: 1.0})
            with self.subTest(name=name, case="ceiling is admitted"):
                validator.ArtifactSetLimits(**{name: ceiling})
                validator.ArtifactSetLimits(**{name: 0})


class ValidArtifactSetTests(ArtifactSetCase):
    def test_valid_set_is_validated_but_unjoined(self) -> None:
        model = self.validated()
        self.assertEqual(model.runtime_configuration_consistency, "Matched")
        self.assertEqual(model.phase_capture_completeness, "Complete")
        self.assertEqual(model.ordering_evidence, "ContractUpgradeRequired")
        self.assertEqual(model.phase_model.capture_domain, _PHASE_CAPTURE_DOMAIN)
        self.assertEqual(
            model.phase_model.runtime_config_digest, _PHASE_RUNTIME_CONFIG
        )
        document = validator.public_report_document(model)
        self.assertEqual(document["terminal_outcome"], "ArtifactSetValidatedButUnjoined")
        self.assertEqual(document["capture_join"], "UnavailableMissingArtifactFields")
        self.assertEqual(document["frame_join"], "UnavailableNoSharedDomain")
        self.assertEqual(document["draw_join"], "UnavailableNoSharedIdentity")

    def test_matching_runtime_configuration_digests_are_accepted(self) -> None:
        model = self.validated(
            scene=scene_bytes(digest=_PHASE_RUNTIME_CONFIG),
        )
        self.assertEqual(model.runtime_configuration_consistency, "Matched")

    def test_snapshots_are_owned_immutable_bytes_with_digests(self) -> None:
        inputs = self.write_inputs()
        model = validator.validate_artifact_set_paths(**self.path_kwargs(inputs))
        for role in ("phase", "scene", "frontend"):
            snapshot = getattr(model, f"{role}_snapshot")
            self.assertIs(type(snapshot.payload), bytes)
            self.assertEqual(snapshot.payload, Path(inputs[role]).read_bytes())
            self.assertEqual(snapshot.byte_count, len(snapshot.payload))
            self.assertEqual(snapshot.consistency_sha256, inputs[f"{role}_sha256"])

    def test_uppercase_expected_digest_is_normalised(self) -> None:
        inputs = self.write_inputs()
        for key in ("phase_sha256", "scene_sha256", "frontend_sha256"):
            inputs[key] = str(inputs[key]).upper()
        model = validator.validate_artifact_set_paths(**self.path_kwargs(inputs))
        self.assertEqual(model.runtime_configuration_consistency, "Matched")

    def test_incomplete_phase_capture_is_categorised_not_promoted(self) -> None:
        fixtures = _PHASE_FIXTURES
        raw = phase_bytes(
            status=int(fixtures.assembler.TerminalStatus.TelemetryOverflow),
            failure_counts=(1, 0, 0, 0, 0, 0, 0),
        )
        model = self.validated(phase=raw)
        self.assertEqual(model.phase_capture_completeness, "Incomplete")
        self.assertEqual(model.ordering_evidence, "IncompleteCapture")
        document = validator.public_report_document(model)
        self.assertEqual(document["terminal_outcome"], "ArtifactSetValidatedButUnjoined")
        self.assertEqual(document["ordering_evidence"], "IncompleteCapture")

    def test_in_memory_validation_uses_all_three_sibling_parsers(self) -> None:
        phase, scene, frontend = validator.validate_artifact_set(
            phase_bytes(), scene_bytes(), frontend_bytes()
        )
        self.assertEqual(phase.frame_count, 3)
        self.assertEqual(scene.camera_component_count, 16)
        self.assertEqual(frontend["schema"], "omega-frontend-trace-v1")

    def test_each_invalid_artifact_is_rejected(self) -> None:
        cases = {
            "phase truncated": {"phase": phase_bytes()[:20]},
            "phase magic": {"phase": b"X" + phase_bytes()[1:]},
            "scene truncated": {"scene": scene_bytes()[:20]},
            "scene magic": {"scene": b"X" + scene_bytes()[1:]},
            "frontend not json": {"frontend": b"not json\n"},
            "frontend empty": {"frontend": b""},
            "frontend wrong schema": {
                "frontend": _FRONTEND_FIXTURES.canonical_bytes(
                    {**_FRONTEND_FIXTURES.valid_document(), "schema": "other"}
                )
            },
        }
        for name, keywords in cases.items():
            with self.subTest(name=name):
                inputs = self.write_inputs(**keywords)
                with self.assertRaises(ValueError):
                    validator.validate_artifact_set_paths(**self.path_kwargs(inputs))


class RuntimeConfigurationMismatchTests(ArtifactSetCase):
    def mismatched_inputs(self) -> dict[str, object]:
        other = hashlib.sha256(b"a different synthetic configuration").digest()
        self.assertNotEqual(other, _PHASE_RUNTIME_CONFIG)
        return self.write_inputs(scene=scene_bytes(digest=other))

    def test_mismatched_digest_is_rejected_by_the_api(self) -> None:
        inputs = self.mismatched_inputs()
        with self.assertRaises(validator.RuntimeConfigurationMismatchError):
            validator.validate_artifact_set_paths(**self.path_kwargs(inputs))
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set(
                phase_bytes(),
                scene_bytes(digest=hashlib.sha256(b"x").digest()),
                frontend_bytes(),
            )

    def test_mismatch_cli_fails_closed_and_writes_nothing(self) -> None:
        inputs = self.mismatched_inputs()
        public = self.output_root / "public.json"
        private = self.private_output_path()
        code, stdout, stderr = run_main(
            self.cli_args(inputs, public_output=public, private_output=private)
        )
        self.assertEqual(code, 1)
        self.assertEqual(stdout, "")
        self.assertEqual(stderr, _MISMATCH_LINE)
        self.assertFalse(public.exists())
        self.assertFalse(private.exists())

    def test_mismatch_never_claims_validated_but_unjoined(self) -> None:
        inputs = self.mismatched_inputs()
        _code, stdout, stderr = run_main(self.cli_args(inputs))
        self.assertNotIn("validated", (stdout + stderr).lower())

    def test_directly_built_model_still_reports_categorical_mismatch(self) -> None:
        model = self.validated()
        fake_scene = types.SimpleNamespace(runtime_config_digest=b"\x01" * 32)
        mismatched = validator.ValidatedArtifactSet(
            phase_snapshot=model.phase_snapshot,
            scene_snapshot=model.scene_snapshot,
            frontend_snapshot=model.frontend_snapshot,
            phase_model=model.phase_model,
            scene_model=fake_scene,
            frontend_document=model.frontend_document,
        )
        self.assertEqual(mismatched.runtime_configuration_consistency, "Mismatch")


class InputLimitTests(ArtifactSetCase):
    def test_file_larger_than_caller_limit_is_rejected(self) -> None:
        inputs = self.write_inputs()
        size = len(phase_bytes())
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(
                **self.path_kwargs(inputs),
                limits=validator.ArtifactSetLimits(phase_bytes=size - 1),
            )
        # Exactly at the limit is admitted.
        validator.validate_artifact_set_paths(
            **self.path_kwargs(inputs),
            limits=validator.ArtifactSetLimits(phase_bytes=size),
        )

    def test_each_role_has_its_own_capacity(self) -> None:
        inputs = self.write_inputs()
        sizes = {
            "phase": len(phase_bytes()),
            "scene": len(scene_bytes()),
            "frontend": len(frontend_bytes()),
        }
        for role, size in sizes.items():
            with self.subTest(role=role):
                with self.assertRaises(validator.ArtifactSetValidationError):
                    validator.validate_artifact_set_paths(
                        **self.path_kwargs(inputs),
                        limits=validator.ArtifactSetLimits(
                            **{f"{role}_bytes": size - 1}
                        ),
                    )

    def test_total_input_budget_is_enforced_across_roles(self) -> None:
        inputs = self.write_inputs()
        total = len(phase_bytes()) + len(scene_bytes()) + len(frontend_bytes())
        validator.validate_artifact_set_paths(
            **self.path_kwargs(inputs),
            limits=validator.ArtifactSetLimits(total_input_bytes=total),
        )
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(
                **self.path_kwargs(inputs),
                limits=validator.ArtifactSetLimits(total_input_bytes=total - 1),
            )

    def test_oversized_file_over_hard_ceiling_is_rejected_before_reading(self) -> None:
        path = self.input_root / "huge.bin"
        with open(path, "wb") as stream:
            stream.truncate(validator.MAX_PHASE_BYTES + 1)
        inputs = self.write_inputs()
        inputs["phase"] = path
        inputs["phase_sha256"] = "0" * 64
        with mock.patch.object(validator.hashlib, "sha256") as hasher:
            with self.assertRaises(validator.ArtifactSetValidationError):
                validator.validate_artifact_set_paths(**self.path_kwargs(inputs))
        hasher.assert_not_called()

    def test_public_and_private_output_capacities(self) -> None:
        model = self.validated()
        public = validator.encode_public_report(model)
        private = validator.encode_private_report(model)
        self.assertLessEqual(len(public), validator.MAX_PUBLIC_OUTPUT_BYTES)
        self.assertLessEqual(len(private), validator.MAX_PRIVATE_OUTPUT_BYTES)
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.encode_public_report(
                model,
                limits=validator.ArtifactSetLimits(public_output_bytes=len(public) - 1),
            )
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.encode_private_report(
                model,
                limits=validator.ArtifactSetLimits(
                    private_output_bytes=len(private) - 1
                ),
            )
        validator.encode_public_report(
            model, limits=validator.ArtifactSetLimits(public_output_bytes=len(public))
        )

    def test_cli_output_capacity_failure_writes_nothing(self) -> None:
        inputs = self.write_inputs()
        public = self.output_root / "public.json"
        private = self.private_output_path()
        code, _stdout, stderr = run_main(
            self.cli_args(
                inputs,
                public_output=public,
                private_output=private,
                extra=("--limit", "private_output_bytes=10"),
            )
        )
        self.assertEqual(code, 1)
        self.assertEqual(stderr, _FAIL_LINE)
        self.assertFalse(public.exists())
        self.assertFalse(private.exists())

    def test_unreasonably_tight_cli_limit_rejects_inputs(self) -> None:
        inputs = self.write_inputs()
        public = self.output_root / "public.json"
        code, _stdout, stderr = run_main(
            self.cli_args(inputs, public_output=public, extra=("--limit", "scene_bytes=1"))
        )
        self.assertEqual((code, stderr), (1, _FAIL_LINE))
        self.assertFalse(public.exists())


class ExpectedDigestTests(ArtifactSetCase):
    def test_malformed_expected_digests_are_rejected(self) -> None:
        inputs = self.write_inputs()
        good = str(inputs["phase_sha256"])
        for name, value in {
            "short": good[:-1],
            "long": good + "0",
            "non hex": "g" * 64,
            "empty": "",
            "padded": " " + good[:-1],
            "non-string": 5,
        }.items():
            with self.subTest(name=name):
                changed = dict(inputs, phase_sha256=value)
                with self.assertRaises(validator.ArtifactSetValidationError):
                    validator.validate_artifact_set_paths(**self.path_kwargs(changed))

    def test_wrong_digest_is_rejected_for_every_role(self) -> None:
        for role in ("phase", "scene", "frontend"):
            with self.subTest(role=role):
                inputs = self.write_inputs()
                inputs[f"{role}_sha256"] = "0" * 64
                with self.assertRaises(validator.ArtifactSetValidationError):
                    validator.validate_artifact_set_paths(**self.path_kwargs(inputs))

    def test_modified_file_no_longer_matches_its_digest(self) -> None:
        inputs = self.write_inputs()
        Path(inputs["scene"]).write_bytes(scene_bytes() + b"\x00")
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(**self.path_kwargs(inputs))

    def test_concurrent_change_during_read_is_detected(self) -> None:
        inputs = self.write_inputs()
        real = validator._stream_signature
        calls = {"count": 0}

        def changing(stream: object) -> tuple[int, ...]:
            calls["count"] += 1
            value = real(stream)
            if calls["count"] == 2:  # the post-read handle signature
                return (*value[:3], value[3] + 1, *value[4:])
            return value

        with mock.patch.object(validator, "_stream_signature", changing):
            with self.assertRaises(validator.ArtifactSetValidationError):
                validator.validate_artifact_set_paths(**self.path_kwargs(inputs))

    def test_file_that_differs_from_its_lstat_is_rejected(self) -> None:
        inputs = self.write_inputs()
        real = validator._stream_signature

        def different(stream: object) -> tuple[int, ...]:
            value = real(stream)
            return (value[0], value[1] + 1, *value[2:])

        with mock.patch.object(validator, "_stream_signature", different):
            with self.assertRaises(validator.ArtifactSetValidationError):
                validator.validate_artifact_set_paths(**self.path_kwargs(inputs))


class UnsafePathTests(ArtifactSetCase):
    def test_input_outside_private_root_is_rejected(self) -> None:
        inputs = self.write_inputs()
        outside = self.scratch / "outside.bin"
        outside.write_bytes(phase_bytes())
        changed = dict(inputs, phase=outside)
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(**self.path_kwargs(changed))

    def test_dot_dot_escape_is_rejected(self) -> None:
        inputs = self.write_inputs()
        outside = self.scratch / "outside.bin"
        outside.write_bytes(phase_bytes())
        escaping = os.path.join(str(self.input_root), "..", "outside.bin")
        changed = dict(inputs, phase=escaping)
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(**self.path_kwargs(changed))

    def test_sibling_directory_sharing_a_name_prefix_is_not_inside_root(self) -> None:
        inputs = self.write_inputs()
        lookalike = self.scratch / "in_lookalike"
        lookalike.mkdir()
        outside = lookalike / "phase.bin"
        outside.write_bytes(phase_bytes())
        changed = dict(inputs, phase=outside)
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(**self.path_kwargs(changed))

    def test_root_itself_directory_and_missing_files_are_rejected(self) -> None:
        inputs = self.write_inputs()
        directory = self.input_root / "dir.bin"
        directory.mkdir()
        for name, value in {
            "root itself": self.input_root,
            "directory": directory,
            "missing": self.input_root / "missing.bin",
            "empty": "",
        }.items():
            with self.subTest(name=name):
                changed = dict(inputs, phase=value)
                with self.assertRaises(validator.ArtifactSetValidationError):
                    validator.validate_artifact_set_paths(**self.path_kwargs(changed))

    def test_private_root_must_be_an_existing_directory(self) -> None:
        inputs = self.write_inputs()
        kwargs = self.path_kwargs(inputs)
        kwargs["private_input_root"] = str(inputs["phase"])
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(**kwargs)
        kwargs["private_input_root"] = str(self.scratch / "missing")
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(**kwargs)

    def test_input_through_a_directory_link_is_rejected(self) -> None:
        real = self.scratch / "real"
        real.mkdir()
        payload = phase_bytes()
        (real / "phase.bin").write_bytes(payload)
        link = self.input_root / "linked"
        make_dir_link(link, real)
        self.addCleanup(remove_dir_link, link)
        inputs = self.write_inputs()
        changed = dict(
            inputs,
            phase=link / "phase.bin",
            phase_sha256=sha256_hex(payload),
        )
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(**self.path_kwargs(changed))

    def test_private_root_that_is_a_link_is_rejected(self) -> None:
        real = self.scratch / "real_root"
        real.mkdir()
        inputs = self.write_inputs()
        link = self.scratch / "root_link"
        make_dir_link(link, self.input_root)
        self.addCleanup(remove_dir_link, link)
        kwargs = self.path_kwargs(inputs)
        kwargs["private_input_root"] = str(link)
        for role in ("phase", "scene", "frontend"):
            kwargs[f"{role}_path"] = str(link / f"{role}.bin")
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(**kwargs)

    def test_final_component_file_symlink_is_rejected(self) -> None:
        inputs = self.write_inputs()
        link = self.input_root / "phase_link.bin"
        try:
            os.symlink(inputs["phase"], link)
        except (OSError, NotImplementedError):
            self.skipTest("file symlinks need privileges here; the reparse test covers it")
        changed = dict(inputs, phase=link)
        with self.assertRaises(validator.ArtifactSetValidationError):
            validator.validate_artifact_set_paths(**self.path_kwargs(changed))

    def test_reparse_attribute_alone_is_rejected(self) -> None:
        inputs = self.write_inputs()
        target = os.path.normcase(os.path.abspath(str(inputs["phase"])))
        real_lstat = os.lstat

        class Faked:
            def __init__(self, wrapped: os.stat_result) -> None:
                self._wrapped = wrapped
                self.st_file_attributes = validator._FILE_ATTRIBUTE_REPARSE_POINT

            def __getattr__(self, name: str) -> object:
                return getattr(self._wrapped, name)

        def lstat(path: object, *args: object, **kwargs: object) -> object:
            result = real_lstat(path, *args, **kwargs)
            if os.path.normcase(os.path.abspath(os.fspath(path))) == target:
                return Faked(result)
            return result

        with mock.patch.object(validator.os, "lstat", lstat):
            with self.assertRaises(validator.ArtifactSetValidationError):
                validator.validate_artifact_set_paths(**self.path_kwargs(inputs))

    def test_is_reparse_detects_attribute_bit(self) -> None:
        plain = types.SimpleNamespace(st_file_attributes=0x20)
        reparse = types.SimpleNamespace(st_file_attributes=0x420)
        absent = types.SimpleNamespace()
        self.assertFalse(validator._is_reparse(plain))
        self.assertTrue(validator._is_reparse(reparse))
        self.assertFalse(validator._is_reparse(absent))

    def test_non_string_or_empty_paths_are_rejected(self) -> None:
        for value in (None, "", b"x", 5):
            with self.subTest(value=value):
                with self.assertRaises(validator.ArtifactSetValidationError):
                    validator._absolute_path(value)


class PrivateOutputTests(ArtifactSetCase):
    def run_cli(self, inputs: dict[str, object], private: Path) -> tuple[int, str, str]:
        return run_main(
            self.cli_args(
                inputs,
                public_output=self.output_root / "public.json",
                private_output=private,
            )
        )

    def assert_rejected_before_any_work(self, private: Path) -> None:
        inputs = self.write_inputs()
        public = self.output_root / "public.json"
        with mock.patch.object(validator, "validate_artifact_set_paths") as work:
            code, stdout, stderr = run_main(
                self.cli_args(inputs, public_output=public, private_output=private)
            )
        work.assert_not_called()
        self.assertEqual((code, stdout, stderr), (1, "", _FAIL_LINE))
        self.assertFalse(public.exists())
        self.assertFalse(private.is_file())

    def test_private_output_under_each_ignored_root_is_accepted(self) -> None:
        for root in validator._IGNORED_PRIVATE_ROOTS:
            with self.subTest(root=root):
                directory = REPOSITORY_ROOT / Path(*root.split("/"))
                created = []
                probe = directory
                while not probe.exists():
                    created.append(probe)
                    probe = probe.parent
                directory.mkdir(parents=True, exist_ok=True)
                target = directory / f"artifact_set_probe_{uuid.uuid4().hex}.json"
                try:
                    validated = validator._validate_private_output_path(str(target))
                    self.assertEqual(validated, target)
                finally:
                    for path in created:
                        try:
                            path.rmdir()
                        except OSError:
                            pass

    def test_ignored_roots_are_really_gitignored(self) -> None:
        lines = {
            line.strip()
            for line in (REPOSITORY_ROOT / ".gitignore").read_text(encoding="utf-8").splitlines()
        }
        self.assertEqual(
            set(validator._IGNORED_PRIVATE_ROOTS),
            {"private", "runtime", "analysis/output"},
        )
        for root in validator._IGNORED_PRIVATE_ROOTS:
            self.assertIn(f"/{root}/", lines)

    def test_private_output_outside_repository_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as outside:
            self.assert_rejected_before_any_work(Path(outside) / "private.json")

    def test_private_output_in_tracked_location_is_rejected(self) -> None:
        for relative in ("tools/artifact_set_probe.json", "artifact_set_probe.json"):
            with self.subTest(relative=relative):
                self.assert_rejected_before_any_work(REPOSITORY_ROOT / relative)

    def test_private_output_named_like_a_root_is_rejected(self) -> None:
        # ``/private/`` ignores directories only; a *file* called ``private``
        # at the repository root is trackable.
        for name in validator._IGNORED_PRIVATE_ROOTS:
            if "/" in name:
                continue
            with self.subTest(name=name):
                self.assert_rejected_before_any_work(REPOSITORY_ROOT / name)

    def test_private_output_dot_dot_escape_is_rejected(self) -> None:
        escaping = os.path.join(
            str(REPOSITORY_ROOT), "runtime", "..", "tools", "probe.json"
        )
        self.assert_rejected_before_any_work(Path(escaping))

    def test_private_output_root_prefix_lookalike_is_rejected(self) -> None:
        self.assert_rejected_before_any_work(REPOSITORY_ROOT / "runtime_extra" / "p.json")
        self.assert_rejected_before_any_work(REPOSITORY_ROOT / "privateer.json")

    def test_private_output_missing_parent_is_rejected(self) -> None:
        self.assert_rejected_before_any_work(self.scratch / "missing" / "private.json")

    def test_private_output_under_a_link_is_rejected(self) -> None:
        real = self.scratch / "real_out"
        real.mkdir()
        link = self.scratch / "link_out"
        make_dir_link(link, real)
        self.addCleanup(remove_dir_link, link)
        self.assert_rejected_before_any_work(link / "private.json")
        self.assertEqual(list(real.iterdir()), [])

    def test_private_output_must_differ_from_public_output(self) -> None:
        inputs = self.write_inputs()
        same = self.private_output_path("same.json")
        with mock.patch.object(validator, "validate_artifact_set_paths") as work:
            code, _stdout, stderr = run_main(
                self.cli_args(inputs, public_output=same, private_output=same)
            )
        work.assert_not_called()
        self.assertEqual((code, stderr), (1, _FAIL_LINE))
        self.assertFalse(same.exists())

    def test_existing_private_output_is_never_overwritten(self) -> None:
        inputs = self.write_inputs()
        private = self.private_output_path()
        private.write_bytes(b"keep me")
        public = self.output_root / "public.json"
        code, _stdout, stderr = self.run_cli(inputs, private)
        self.assertEqual((code, stderr), (1, _FAIL_LINE))
        self.assertEqual(private.read_bytes(), b"keep me")
        self.assertFalse(public.exists())

    def test_private_report_is_written_exclusively_and_canonically(self) -> None:
        inputs = self.write_inputs()
        private = self.private_output_path()
        public = self.output_root / "public.json"
        code, stdout, stderr = self.run_cli(inputs, private)
        self.assertEqual((code, stdout, stderr), (2, "", _UNJOINED_LINE))
        model = validator.validate_artifact_set_paths(**self.path_kwargs(inputs))
        self.assertEqual(private.read_bytes(), validator.encode_private_report(model))
        self.assertEqual(public.read_bytes(), validator.encode_public_report(model))
        document = json.loads(private.read_text(encoding="ascii"))
        self.assertIs(document["consistency_values_are_authentication"], False)
        phase, scene, frontend = document["artifacts"]
        self.assertEqual(phase["capture_domain"], _PHASE_CAPTURE_DOMAIN.hex())
        self.assertEqual(phase["runtime_config_digest"], _PHASE_RUNTIME_CONFIG.hex())
        self.assertEqual(scene["runtime_config_digest"], _PHASE_RUNTIME_CONFIG.hex())
        self.assertEqual(scene["capture_domain"], "UnavailableMissingArtifactField")
        self.assertEqual(frontend["runtime_config_digest"], "UnavailableMissingArtifactField")
        self.assertEqual(phase["consistency_sha256"], inputs["phase_sha256"])

    def test_private_write_failure_writes_no_public_report(self) -> None:
        inputs = self.write_inputs()
        private = self.private_output_path()
        public = self.output_root / "public.json"
        real = validator._write_new_file
        calls: list[str] = []

        def failing(path: object, payload: bytes) -> None:
            calls.append(os.fspath(path))
            raise OSError("synthetic private write failure")

        with mock.patch.object(validator, "_write_new_file", failing):
            code, stdout, stderr = self.run_cli(inputs, private)
        self.assertEqual((code, stdout, stderr), (1, "", _FAIL_LINE))
        self.assertEqual(calls, [str(private)])  # private first, then stop
        self.assertFalse(public.exists())
        self.assertFalse(private.exists())
        self.assertIsNotNone(real)

    def test_private_is_written_before_public(self) -> None:
        inputs = self.write_inputs()
        private = self.private_output_path()
        order: list[str] = []
        real = validator._write_new_file

        def recording(path: object, payload: bytes) -> None:
            order.append(os.fspath(path))
            real(path, payload)

        with mock.patch.object(validator, "_write_new_file", recording):
            code, _stdout, _stderr = self.run_cli(inputs, private)
        self.assertEqual(code, 2)
        self.assertEqual(
            order, [str(private), str(self.output_root / "public.json")]
        )

    def test_short_private_write_is_an_error_and_no_public_report(self) -> None:
        inputs = self.write_inputs()
        private = self.private_output_path()
        public = self.output_root / "public.json"

        class ShortStream:
            def __init__(self, stream: object) -> None:
                self._stream = stream

            def __enter__(self) -> "ShortStream":
                self._stream.__enter__()
                return self

            def __exit__(self, *details: object) -> object:
                return self._stream.__exit__(*details)

            def write(self, view: object) -> int:
                return self._stream.write(b"")

            def flush(self) -> None:
                self._stream.flush()

        real_open = open

        def short_open(path: object, mode: str = "r", *args: object, **kwargs: object) -> object:
            stream = real_open(path, mode, *args, **kwargs)
            if os.fspath(path) == str(private):
                return ShortStream(stream)
            return stream

        with mock.patch("builtins.open", short_open):
            code, _stdout, stderr = self.run_cli(inputs, private)
        self.assertEqual((code, stderr), (1, _FAIL_LINE))
        self.assertFalse(public.exists())

    def test_public_write_failure_after_private_is_reported_and_not_hidden(self) -> None:
        inputs = self.write_inputs()
        private = self.private_output_path()
        public = self.output_root / "public.json"
        public.write_bytes(b"pre-existing")
        code, stdout, stderr = self.run_cli(inputs, private)
        # The pre-existing public file is never overwritten, the failure is
        # reported as a failure (not as a validation success), and the private
        # file stays (failed exclusive outputs are not deleted by pathname).
        self.assertEqual((code, stdout, stderr), (1, "", _FAIL_LINE))
        self.assertEqual(public.read_bytes(), b"pre-existing")
        self.assertTrue(private.exists())


class PublicOutputTests(ArtifactSetCase):
    def test_bad_public_parent_is_rejected_before_private_output_exists(self) -> None:
        inputs = self.write_inputs()
        private = self.private_output_path()
        public = self.scratch / "missing" / "public.json"
        with mock.patch.object(validator, "validate_artifact_set_paths") as work:
            code, _stdout, stderr = run_main(
                self.cli_args(inputs, public_output=public, private_output=private)
            )
        work.assert_not_called()
        self.assertEqual((code, stderr), (1, _FAIL_LINE))
        self.assertFalse(private.exists())

    def test_public_output_through_a_link_is_rejected(self) -> None:
        inputs = self.write_inputs()
        real = self.scratch / "real_public"
        real.mkdir()
        link = self.scratch / "link_public"
        make_dir_link(link, real)
        self.addCleanup(remove_dir_link, link)
        code, _stdout, stderr = run_main(
            self.cli_args(inputs, public_output=link / "public.json")
        )
        self.assertEqual((code, stderr), (1, _FAIL_LINE))
        self.assertEqual(list(real.iterdir()), [])

    def test_existing_public_output_is_never_overwritten(self) -> None:
        inputs = self.write_inputs()
        public = self.output_root / "public.json"
        public.write_bytes(b"keep me")
        code, _stdout, stderr = run_main(self.cli_args(inputs, public_output=public))
        self.assertEqual((code, stderr), (1, _FAIL_LINE))
        self.assertEqual(public.read_bytes(), b"keep me")


class PublicReportPrivacyTests(ArtifactSetCase):
    EXPECTED_PUBLIC = {
        "schema": "openomega-public-frontend-artifact-set-preflight-v1",
        "terminal_outcome": "ArtifactSetValidatedButUnjoined",
        "artifact_validation": [
            {"role": "phase", "outcome": "Validated"},
            {"role": "scene", "outcome": "Validated"},
            {"role": "frontend", "outcome": "Validated"},
        ],
        "phase_capture_completeness": "Complete",
        "runtime_configuration_consistency": "Matched",
        "capture_join": "UnavailableMissingArtifactFields",
        "frame_join": "UnavailableNoSharedDomain",
        "draw_join": "UnavailableNoSharedIdentity",
        "ordering_evidence": "ContractUpgradeRequired",
    }

    def test_public_report_is_exactly_the_fixed_categorical_document(self) -> None:
        # Same configuration on both sides; scene digest must match the phase.
        inputs = self.write_inputs(scene=scene_bytes(digest=_PHASE_RUNTIME_CONFIG))
        public = self.output_root / "public.json"
        code, _stdout, _stderr = run_main(self.cli_args(inputs, public_output=public))
        self.assertEqual(code, 2)
        raw = public.read_bytes()
        self.assertTrue(raw.endswith(b"\n"))
        self.assertEqual(json.loads(raw), self.EXPECTED_PUBLIC)
        self.assertLessEqual(len(raw), validator.MAX_PUBLIC_OUTPUT_BYTES)
        raw.decode("ascii")

    def test_public_report_leaks_nothing_private(self) -> None:
        scene = scene_bytes(digest=_PHASE_RUNTIME_CONFIG)
        inputs = self.write_inputs(scene=scene)
        public = self.output_root / "public.json"
        private = self.private_output_path()
        code, stdout, stderr = run_main(
            self.cli_args(inputs, public_output=public, private_output=private)
        )
        self.assertEqual(code, 2)
        report = public.read_bytes().decode("ascii")
        everything = report + stdout + stderr
        secrets = [
            _PHASE_CAPTURE_DOMAIN.hex(),
            _PHASE_RUNTIME_CONFIG.hex(),
            _SCENE_RUNTIME_CONFIG.hex(),
            inputs["phase_sha256"],
            inputs["scene_sha256"],
            inputs["frontend_sha256"],
            str(self.scratch),
            str(self.input_root),
            str(self.output_root),
            self.scratch.name,
            "phase.bin",
            "scene.bin",
            "frontend.bin",
            "private.json",
            str(REPOSITORY_ROOT),
            os.path.expanduser("~"),
            os.environ.get("USERNAME", "\0unset"),
            os.environ.get("COMPUTERNAME", "\0unset"),
        ]
        lowered = everything.lower()
        for secret in secrets:
            with self.subTest(secret=secret[:6]):
                self.assertNotIn(secret.lower(), lowered)
        # Nothing numeric from the private side (sizes, counts) either.
        self.assertNotRegex(report.replace("-v1", ""), r"\d")
        for forbidden in ("byte_count", "frame_count", "digest", "sha256", "domain"):
            self.assertNotIn(forbidden, report)
        # The detail exists only in the explicitly selected private file.
        detail = private.read_text(encoding="ascii")
        self.assertIn(_PHASE_CAPTURE_DOMAIN.hex(), detail)

    def test_public_values_come_from_a_closed_vocabulary(self) -> None:
        model = self.validated(scene=scene_bytes(digest=_PHASE_RUNTIME_CONFIG))
        document = validator.public_report_document(model)

        def strings(value: object) -> list[str]:
            if isinstance(value, str):
                return [value]
            if isinstance(value, dict):
                return [item for pair in value.items() for part in pair for item in strings(part)]
            if isinstance(value, list):
                return [item for part in value for item in strings(part)]
            raise AssertionError(f"non-categorical public value {type(value)}")

        vocabulary = set(strings(self.EXPECTED_PUBLIC)) | {
            "Incomplete",
            "Mismatch",
            "IncompleteCapture",
        }
        self.assertLessEqual(set(strings(document)), vocabulary)

    def test_failure_diagnostics_are_fixed_and_identity_free(self) -> None:
        inputs = self.write_inputs()
        broken = [
            dict(inputs, phase_sha256="0" * 64),  # digest mismatch
            dict(inputs, scene=self.input_root / "missing.bin"),
            dict(inputs, phase=self.scratch / "outside.bin"),
        ]
        for index, changed in enumerate(broken):
            with self.subTest(index=index):
                code, stdout, stderr = run_main(self.cli_args(changed))
                self.assertEqual((code, stdout, stderr), (1, "", _FAIL_LINE))
                for fragment in (str(self.scratch), self.scratch.name, "missing.bin", "0" * 16):
                    self.assertNotIn(fragment, stdout + stderr)
        code, stdout, stderr = run_main(["--bogus"])
        self.assertEqual((code, stdout, stderr), (1, "", _FAIL_LINE))
        self.assertFalse((self.output_root / "public.json").exists())

    def test_every_stderr_is_one_of_the_fixed_lines(self) -> None:
        inputs = self.write_inputs()
        _code, _stdout, stderr = run_main(self.cli_args(inputs))
        self.assertIn(stderr, _FIXED_STDERR)


class CliParsingTests(ArtifactSetCase):
    def test_help_is_identity_free_and_exits_zero(self) -> None:
        for flag in ("-h", "--help"):
            with self.subTest(flag=flag):
                code, stdout, stderr = run_main([flag])
                self.assertEqual((code, stderr), (0, ""))
                self.assertTrue(stdout.startswith("usage: validate_frontend_artifact_set.py"))

    def test_missing_required_option_is_rejected(self) -> None:
        inputs = self.write_inputs()
        arguments = self.cli_args(inputs)
        index = arguments.index("--scene")
        del arguments[index : index + 2]
        self.assertEqual(run_main(arguments)[0], 1)

    def test_repeated_unknown_and_valueless_options_are_rejected(self) -> None:
        inputs = self.write_inputs()
        base = self.cli_args(inputs)
        cases = {
            "repeated option": base + ["--phase", str(inputs["phase"])],
            "unknown option": base + ["--other", "x"],
            "valueless": base + ["--private-output"],
            "valueless limit": base + ["--limit"],
            "repeated limit": base + ["--limit", "phase_bytes=1", "--limit", "phase_bytes=2"],
            "unknown limit": base + ["--limit", "bogus=1"],
            "malformed limit": base + ["--limit", "phase_bytes"],
            "non-decimal limit": base + ["--limit", "phase_bytes=0x10"],
            "negative limit": base + ["--limit", "phase_bytes=-1"],
            "unicode digit limit": base + ["--limit", "phase_bytes=\u0663"],
            "limit above ceiling": base + ["--limit", f"phase_bytes={validator.MAX_PHASE_BYTES + 1}"],
            "empty value": [*base[:1], "", *base[2:]],
        }
        for name, arguments in cases.items():
            with self.subTest(name=name):
                code, stdout, stderr = run_main(arguments)
                self.assertEqual((code, stdout, stderr), (1, "", _FAIL_LINE))
                self.assertFalse((self.output_root / "public.json").exists())

    def test_argument_count_and_byte_capacities(self) -> None:
        too_many = ["--limit", "phase_bytes=1"] * (validator.MAX_CLI_ARGUMENTS // 2 + 1)
        self.assertEqual(run_main(too_many), (1, "", _FAIL_LINE))
        too_long = ["--phase", "x" * (validator.MAX_CLI_ARGUMENT_BYTES + 1)]
        self.assertEqual(run_main(too_long), (1, "", _FAIL_LINE))

    def test_string_capacity_is_enforced_per_value(self) -> None:
        inputs = self.write_inputs()
        long_name = self.output_root / ("x" * (validator.MAX_STRING_BYTES + 1))
        code, _stdout, stderr = run_main(self.cli_args(inputs, public_output=long_name))
        self.assertEqual((code, stderr), (1, _FAIL_LINE))
        # A tighter caller capacity applies to the regular options too.
        code, _stdout, stderr = run_main(
            self.cli_args(inputs, extra=("--limit", "string_bytes=8"))
        )
        self.assertEqual((code, stderr), (1, _FAIL_LINE))

    def test_limit_option_tightens_but_valid_run_still_succeeds(self) -> None:
        inputs = self.write_inputs()
        code, _stdout, stderr = run_main(
            self.cli_args(inputs, extra=("--limit", "phase_bytes=65536"))
        )
        self.assertEqual((code, stderr), (2, _UNJOINED_LINE))

    def test_success_is_never_exit_zero(self) -> None:
        # Exit 0 would claim a join the contracts cannot support.
        inputs = self.write_inputs()
        code, _stdout, _stderr = run_main(self.cli_args(inputs))
        self.assertEqual(code, 2)

    def test_real_subprocess_exit_code_and_streams(self) -> None:
        inputs = self.write_inputs()
        public = self.output_root / "public.json"
        completed = subprocess.run(
            [
                sys.executable,
                "-B",
                str(REPOSITORY_ROOT / "tools" / "validate_frontend_artifact_set.py"),
                *self.cli_args(inputs, public_output=public),
            ],
            capture_output=True,
            check=False,
            timeout=60,
        )
        self.assertEqual(completed.returncode, 2)
        self.assertEqual(completed.stdout, b"")
        self.assertIn(
            completed.stderr.decode("ascii").replace("\r\n", "\n"), _FIXED_STDERR
        )
        self.assertTrue(public.exists())

    def test_ascii_line_writer_supports_text_only_streams(self) -> None:
        stream = io.StringIO()
        validator._write_ascii_line(stream, "text")
        self.assertEqual(stream.getvalue(), "text\n")
        binary = io.BytesIO()
        wrapper = io.TextIOWrapper(binary, encoding="ascii", newline="\n")
        validator._write_ascii_line(wrapper, "binary")
        wrapper.flush()
        self.assertEqual(binary.getvalue(), b"binary\n")


if __name__ == "__main__":
    unittest.main()
