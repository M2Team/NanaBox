import json
import unittest
from pathlib import Path

from jsonschema import Draft7Validator


SCHEMA_PATH = Path(__file__).resolve().parents[1] / "Documents" / "ConfigurationSchema.json"


def vm_config(version=1, **properties):
    configuration = {
        "Type": "VirtualMachine",
        "Version": version,
        "Name": "SchemaTest",
        "GuestType": "Linux",
    }
    configuration.update(properties)
    return {"NanaBox": configuration}


class ConfigurationSchemaTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with SCHEMA_PATH.open(encoding="utf-8-sig") as schema_file:
            cls.schema = json.load(schema_file)
        Draft7Validator.check_schema(cls.schema)
        cls.validator = Draft7Validator(cls.schema)

    def assert_valid(self, instance):
        self.assertEqual([], list(self.validator.iter_errors(instance)))

    def assert_invalid(self, instance):
        self.assertTrue(list(self.validator.iter_errors(instance)))

    def test_base_versions_one_through_five_are_supported(self):
        for version in (1, 2, 3, 4, 5):
            with self.subTest(version=version):
                self.assert_valid(vm_config(version))

    def test_future_version_is_rejected(self):
        self.assert_invalid(vm_config(6))

    def test_dynamic_mac_with_last_observed_address_is_valid(self):
        self.assert_valid(vm_config(4, NetworkAdapters=[{
            "Connected": True,
            "MacAddressMode": "Dynamic",
            "MacAddress": "00-15-5D-12-34-56",
        }]))

    def test_explicit_mac_mode_requires_version_four(self):
        self.assert_invalid(vm_config(3, NetworkAdapters=[{
            "Connected": True,
            "MacAddressMode": "Dynamic",
        }]))

    def test_dynamic_stale_mac_metadata_does_not_apply_static_unicast_rules(self):
        self.assert_valid(vm_config(4, NetworkAdapters=[{
            "Connected": True,
            "MacAddressMode": "Dynamic",
            "MacAddress": "01-00-5E-00-00-01",
        }]))

    def test_static_mac_compact_and_colon_forms_are_valid(self):
        for address in ("00155d123456", "00:15:5d:12:34:56"):
            with self.subTest(address=address):
                self.assert_valid(vm_config(4, NetworkAdapters=[{
                    "Connected": True,
                    "MacAddressMode": "Static",
                    "MacAddress": address,
                }]))

    def test_static_mac_requires_nonzero_unicast_address(self):
        for adapter in (
            {"Connected": True, "MacAddressMode": "Static"},
            {"Connected": True, "MacAddressMode": "Static", "MacAddress": "00-00-00-00-00-00"},
            {"Connected": True, "MacAddressMode": "Static", "MacAddress": "01-00-5E-00-00-01"},
        ):
            with self.subTest(adapter=adapter):
                self.assert_invalid(vm_config(4, NetworkAdapters=[adapter]))

    def test_unknown_port_setting_is_rejected(self):
        self.assert_invalid(vm_config(3, NetworkAdapters=[{
            "Connected": True,
            "PortSettings": {"UnknownPolicy": True},
        }]))

    def test_port_settings_require_version_three(self):
        adapter = {"Connected": True, "PortSettings": {}}
        self.assert_invalid(vm_config(2, NetworkAdapters=[adapter]))
        self.assert_valid(vm_config(3, NetworkAdapters=[adapter]))

    def test_mac_and_port_features_use_the_highest_required_version(self):
        self.assert_valid(vm_config(4, NetworkAdapters=[{
            "Connected": True,
            "MacAddressMode": "Dynamic",
            "PortSettings": {},
        }]))

    def test_adapter_scsi_and_video_properties_require_objects_of_expected_types(self):
        cases = (
            {"NetworkAdapters": {}},
            {"ScsiDevices": {}},
            {"VideoMonitor": []},
        )
        for properties in cases:
            with self.subTest(properties=properties):
                self.assert_invalid(vm_config(1, **properties))

    def test_plan9_share_requires_path(self):
        self.assert_invalid(vm_config(4, Plan9Shares=[{"Name": "Share"}]))

    def test_gpu_list_requires_selected_devices(self):
        self.assert_invalid(vm_config(1, Gpu={"AssignmentMode": "List"}))

    def test_guest_filesystem_access_defaults_and_disabled_preferences_are_valid(self):
        self.assert_valid(vm_config(4, GuestFilesystemAccess={}))
        self.assert_valid(vm_config(4, GuestFilesystemAccess={"Enabled": False}))
        self.assert_valid(vm_config(4, GuestFilesystemAccess={"Enabled": False, "ReadOnly": False}))

    def test_guest_filesystem_access_enabled_requires_alias_and_explicit_sid(self):
        valid = {
            "Enabled": True,
            "ReadOnly": True,
            "Alias": "GuestFiles",
            "AuthorizedUserSids": ["S-1-5-21-111-222-333-1001"],
        }
        self.assert_valid(vm_config(4, GuestFilesystemAccess=valid))
        for access in (
            {"Enabled": True, "AuthorizedUserSids": valid["AuthorizedUserSids"]},
            {"Enabled": True, "Alias": "GuestFiles"},
            {"Enabled": True, "Alias": "", "AuthorizedUserSids": valid["AuthorizedUserSids"]},
            {"Enabled": True, "Alias": "GuestFiles", "AuthorizedUserSids": []},
        ):
            with self.subTest(access=access):
                self.assert_invalid(vm_config(4, GuestFilesystemAccess=access))

    def test_guest_filesystem_access_rejects_unknown_keys_and_wrong_types(self):
        for access in (
            None,
            [],
            {"Enabled": "false"},
            {"ReadOnly": 1},
            {"Alias": 7},
            {"AuthorizedUserSids": "S-1-5-21-1-2-3-4"},
            {"AuthorizedUserSids": [7]},
            {"Unknown": True},
        ):
            with self.subTest(access=access):
                self.assert_invalid(vm_config(4, GuestFilesystemAccess=access))

    def test_guest_filesystem_access_accepts_canonical_windows_and_entra_sids(self):
        for sid in (
            "S-1-5-21-111-222-333-1001",
            "S-1-12-1-321-654-987-123",
            "S-1-5-21-4294967295-0-0-4294967295",
        ):
            with self.subTest(sid=sid):
                self.assert_valid(vm_config(4, GuestFilesystemAccess={
                    "Enabled": True, "Alias": "GuestFiles", "AuthorizedUserSids": [sid],
                }))

    def test_guest_filesystem_access_rejects_noncanonical_sid_shapes(self):
        for sid in (
            "S-1-5-21-01-2-3-4",
            "S-1-5-21-1-2-3",
            "S-1-5-21-1-2-3-4-5",
            "S-1-5-22-1-2-3-4",
            "S-1-5-32-544",
        ):
            with self.subTest(sid=sid):
                self.assert_invalid(vm_config(4, GuestFilesystemAccess={
                    "Enabled": True, "Alias": "GuestFiles", "AuthorizedUserSids": [sid],
                }))

    def test_guest_filesystem_access_enforces_collection_and_alias_lengths(self):
        sids = [f"S-1-5-21-111-222-333-{index}" for index in range(64)]
        self.assert_valid(vm_config(4, GuestFilesystemAccess={
            "Enabled": True, "Alias": "a" * 200, "AuthorizedUserSids": sids,
        }))
        self.assert_invalid(vm_config(4, GuestFilesystemAccess={
            "Enabled": True, "Alias": "a" * 201, "AuthorizedUserSids": sids[:1],
        }))
        self.assert_invalid(vm_config(4, GuestFilesystemAccess={
            "Enabled": True, "Alias": "GuestFiles", "AuthorizedUserSids": sids + ["S-1-5-21-111-222-333-999"],
        }))


if __name__ == "__main__":
    unittest.main()
