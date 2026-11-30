import json
import unittest
from copy import deepcopy
from pathlib import Path

from jsonschema import Draft202012Validator


ROOT = Path(__file__).resolve().parents[1]
SCHEMA_PATH = ROOT / "Documents" / "GuestCheckpointProtocol.schema.json"
EPOCH = "8f7a6b5c-4d3e-4210-9abc-def012345678"
NONCE = "0123456789abcdef" * 4
TOKEN = "abcdef0123456789" * 4


class GuestCheckpointProtocolTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.schema = json.loads(SCHEMA_PATH.read_text(encoding="utf-8-sig"))
        Draft202012Validator.check_schema(cls.schema)
        # Keep the published URN $id assertion, but use a hierarchical base
        # URI for local fragment resolution on older jsonschema 4.17 builds.
        validator_schema = deepcopy(cls.schema)
        validator_schema["$id"] = "https://example.invalid/guest-checkpoint/request-v1"
        cls.validator = Draft202012Validator(validator_schema)

    @classmethod
    def valid(cls, request_type="Query", settings=None):
        if settings is None:
            settings = {}
        return {
            "Version": 1,
            "ResourceType": "Checkpoint",
            "RequestType": request_type,
            "Settings": settings,
        }

    def assert_valid(self, value):
        self.assertEqual([], list(self.validator.iter_errors(value)))

    def assert_invalid(self, value):
        self.assertNotEqual([], list(self.validator.iter_errors(value)))

    def test_schema_and_query_shape(self):
        self.assertEqual("https://json-schema.org/draft/2020-12/schema", self.schema["$schema"])
        self.assert_valid(self.valid())
        self.assert_invalid(self.valid(settings={"Unexpected": True}))
        self.assert_invalid(self.valid(request_type="Unknown"))
        self.assert_invalid({**self.valid(), "Version": 2})
        self.assert_invalid({**self.valid(), "Extra": "not allowed"})

    def test_freeze_requires_canonical_nonzero_epoch_and_nonce(self):
        settings = {"RuntimeEpoch": EPOCH, "OperationNonce": NONCE}
        self.assert_valid(self.valid("Freeze", settings))
        for epoch in (
            "00000000-0000-0000-0000-000000000000",
            "8F7A6B5C-4D3E-4210-9ABC-DEF012345678",
            "8f7a6b5c4d3e42109abcdef012345678",
        ):
            self.assert_invalid(self.valid("Freeze", {**settings, "RuntimeEpoch": epoch}))
        for nonce in ("", "z" * 64, "0" * 63, "A" * 64):
            self.assert_invalid(self.valid("Freeze", {**settings, "OperationNonce": nonce}))
        self.assert_invalid(self.valid("Freeze", {**settings, "Unexpected": 1}))
        self.assert_invalid(self.valid("Freeze", {"RuntimeEpoch": EPOCH}))

    def test_thaw_requires_matching_fields_and_token_shape(self):
        settings = {"RuntimeEpoch": EPOCH, "OperationNonce": NONCE, "Token": TOKEN}
        self.assert_valid(self.valid("Thaw", settings))
        self.assert_invalid(self.valid("Thaw", {**settings, "Token": "bad"}))
        self.assert_invalid(self.valid("Thaw", {**settings, "OperationNonce": "f" * 64, "Unexpected": True}))
        self.assert_invalid(self.valid("Thaw", {"RuntimeEpoch": EPOCH, "OperationNonce": NONCE}))


if __name__ == "__main__":
    unittest.main(verbosity=2)
