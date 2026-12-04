"""The reflbo fields blueprint (D48, spec §12.12) in Home Assistant core, with mqtt.publish caught.

Runs HA's own automation, blueprint and template code against a fake display: its Next sync sensor and Sync mode
select on one MQTT device, as the display's discovery makes them. Not part of ctest, as it needs Home Assistant:

    uv venv --python 3.13 ha/.venv && uv pip install --python ha/.venv/bin/python -r ha/tests/requirements.txt
    ha/.venv/bin/python -m pytest ha/tests -q
"""

import asyncio
import datetime as dt
import json
import pathlib
import re
import shutil

import pytest
from homeassistant.components.mqtt import MQTT_PUBLISH_SCHEMA
from homeassistant.core import HomeAssistant, ServiceCall
from homeassistant.helpers import device_registry as dr
from homeassistant.helpers import entity_registry as er
from homeassistant.setup import async_setup_component
from homeassistant.util import dt as dt_util
from pytest_homeassistant_custom_component.common import MockConfigEntry, async_fire_time_changed

BLUEPRINT = pathlib.Path(__file__).resolve().parents[1] / "blueprints" / "reflbo_fields.yaml"
BOARD = "reflbo-bb94"
NEXT_SYNC = "sensor.reflbo_bb94_next_sync"
SYNC_MODE = "select.reflbo_bb94_sync_mode"
KEY = re.compile(r"^[a-z0-9_]{1,23}$")  # ha_key_valid() on the display


@pytest.fixture
def published(hass: HomeAssistant) -> list[dict]:
    """The display's device and entities, and every mqtt.publish, validated as HA's MQTT validates it."""
    dest = pathlib.Path(hass.config.path("blueprints/automation/reflbo"))
    dest.mkdir(parents=True, exist_ok=True)
    shutil.copy(BLUEPRINT, dest / "reflbo_fields.yaml")
    entry = MockConfigEntry(domain="mqtt")
    entry.add_to_hass(hass)
    device = dr.async_get(hass).async_get_or_create(
        config_entry_id=entry.entry_id, identifiers={("mqtt", BOARD)}, name=BOARD)
    reg = er.async_get(hass)
    for domain, object_id in (("sensor", "next_sync"), ("select", "sync_mode")):
        reg.async_get_or_create(domain, "mqtt", f"{BOARD}_{object_id}", suggested_object_id=f"reflbo_bb94_{object_id}",
                                device_id=device.id, config_entry=entry)
    hass.states.async_set(SYNC_MODE, "times", {"options": ["times", "interval", "always", "manual"]})
    calls: list[dict] = []

    async def publish(call: ServiceCall) -> None:
        calls.append(dict(call.data))

    hass.services.async_register("mqtt", "publish", publish, schema=MQTT_PUBLISH_SCHEMA)
    return calls


def entities(hass: HomeAssistant) -> None:
    hass.states.async_set("sensor.outside_temperature", "12.5",
                          {"unit_of_measurement": "°C", "friendly_name": "Outside temperature",
                           "state_class": "measurement"})
    hass.states.async_set("binary_sensor.front_door", "on", {"device_class": "door", "friendly_name": "Front door"})
    hass.states.async_set("sensor.temp", "unavailable", {"unit_of_measurement": "°C"})  # a number though unavailable
    hass.states.async_set("binary_sensor.temp", "off", {"friendly_name": "Temp"})  # the same object id
    hass.states.async_set("sensor.last_boot", "2026-12-01T05:04:03+00:00", {"device_class": "timestamp"})
    hass.states.async_set("sensor.a_very_long_object_id_for_a_sensor_xyz", "3", {})


async def automation(hass: HomeAssistant, chosen: list[str], overrides: dict | None = None) -> None:
    inputs = {"next_sync": NEXT_SYNC, "entities": chosen}
    if overrides is not None:
        inputs["overrides"] = overrides
    assert await async_setup_component(hass, "automation", {"automation": [
        {"id": "reflbo_fields", "alias": "reflbo fields",
         "use_blueprint": {"path": "reflbo/reflbo_fields.yaml", "input": inputs}}]})
    await hass.async_block_till_done()


async def reload(hass: HomeAssistant) -> None:
    """What saving the automation in the UI ends in: automation.reload of its id fires automation_reloaded once the
    new automation is set up (homeassistant/components/automation/services.py). This config has no file to reload
    from, so the event alone."""
    hass.bus.async_fire("automation_reloaded")
    await hass.async_block_till_done()


def the_list(published: list[dict]) -> dict:
    lists = [c for c in published if c["topic"] == f"reflbo/{BOARD}/fields/ha"]
    assert lists, published
    assert lists[-1]["retain"] is True and lists[-1]["qos"] == 1
    return json.loads(lists[-1]["payload"])


def values(published: list[dict]) -> dict[str, str]:
    prefix = f"reflbo/{BOARD}/ha/"
    return {c["topic"][len(prefix):]: c["payload"] for c in published if c["topic"].startswith(prefix)}


async def test_the_list_and_the_values_go_out_when_it_is_saved(hass: HomeAssistant, published: list[dict]) -> None:
    hass.states.async_set(NEXT_SYNC, (dt_util.utcnow() + dt.timedelta(hours=3)).isoformat(),
                          {"device_class": "timestamp"})
    entities(hass)
    chosen = ["sensor.outside_temperature", "binary_sensor.front_door", "sensor.temp", "binary_sensor.temp",
              "sensor.last_boot", "sensor.a_very_long_object_id_for_a_sensor_xyz"]
    assert await async_setup_component(hass, "binary_sensor", {})  # its translations, for state_translated
    await automation(hass, chosen, {"sensor.outside_temperature": {
        "label": "Outside", "decimals": 1, "place": [{"preset": "home", "slot": "s2", "show": "chart"}]}})
    await reload(hass)
    doc = the_list(published)
    assert doc["schema"] == 1
    fields = {f["key"]: f for f in doc["fields"]}
    assert list(fields) == ["outside_temperature", "front_door", "temp", "temp_2", "last_boot",
                            "a_very_long_object_id_f"]
    assert all(KEY.match(k) for k in fields)
    assert len({f["topic"] for f in doc["fields"]}) == len(fields)
    out = fields["outside_temperature"]
    assert out == {"key": "outside_temperature", "topic": f"reflbo/{BOARD}/ha/outside_temperature", "kind": "number",
                   "label": "Outside", "unit": "°C", "precision": 1,
                   "place": [{"preset": "home", "slot": "s2", "show": "chart"}]}
    assert fields["front_door"]["kind"] == "text" and fields["front_door"]["label"] == "Front door"
    assert fields["temp"]["kind"] == "number"  # its unit says so while it is unavailable
    assert fields["temp_2"]["kind"] == "text"
    assert fields["last_boot"]["kind"] == "time"
    got = values(published)
    assert got["outside_temperature"] == "12.5"
    assert got["temp"] == "unavailable"
    assert got["last_boot"] == "2026-12-01T05:04:03+00:00"
    assert got["front_door"] == "Open"  # HA's words for a door's "on", in its language
    assert all(c["retain"] is True and c["qos"] == 1 for c in published)


async def test_the_values_go_out_before_the_next_sync(hass: HomeAssistant, published: list[dict]) -> None:
    entities(hass)
    at = dt_util.utcnow().replace(microsecond=0) + dt.timedelta(minutes=30)
    hass.states.async_set(NEXT_SYNC, at.isoformat(), {"device_class": "timestamp"})
    await automation(hass, ["sensor.outside_temperature"])
    hass.states.async_set("sensor.outside_temperature", "13.0", {"unit_of_measurement": "°C"})
    await hass.async_block_till_done()
    assert values(published) == {}, "a change while the display syncs on its schedule waits for the sync"
    async_fire_time_changed(hass, at - dt.timedelta(minutes=2, seconds=1))
    await hass.async_block_till_done()
    assert values(published) == {}
    async_fire_time_changed(hass, at - dt.timedelta(minutes=2))
    await hass.async_block_till_done()
    assert values(published) == {"outside_temperature": "13.0"}


async def test_each_change_goes_out_in_sync_mode_always(hass: HomeAssistant, published: list[dict]) -> None:
    entities(hass)
    hass.states.async_set(NEXT_SYNC, (dt_util.utcnow() + dt.timedelta(hours=3)).isoformat(),
                          {"device_class": "timestamp"})
    hass.states.async_set(SYNC_MODE, "always", {"options": ["times", "interval", "always", "manual"]})
    await automation(hass, ["sensor.outside_temperature", "binary_sensor.front_door"])
    hass.states.async_set("sensor.outside_temperature", "14.5", {"unit_of_measurement": "°C"})
    await hass.async_block_till_done()
    assert values(published) == {"outside_temperature": "14.5"}
    hass.states.async_set("sensor.outside_temperature", "14.5", {"unit_of_measurement": "°C", "x": 1})
    await hass.async_block_till_done()
    assert len(published) == 1, "an attribute alone changes nothing"
    hass.states.async_set("sensor.unrelated", "1")
    await hass.async_block_till_done()
    assert len(published) == 1


async def test_each_change_goes_out_without_a_next_sync(hass: HomeAssistant, published: list[dict]) -> None:
    entities(hass)
    hass.states.async_set(NEXT_SYNC, "unknown", {"device_class": "timestamp"})  # sync mode manual
    await automation(hass, ["sensor.outside_temperature"])
    hass.states.async_set("sensor.outside_temperature", "9.0", {"unit_of_measurement": "°C"})
    await hass.async_block_till_done()
    assert values(published) == {"outside_temperature": "9.0"}


async def test_an_empty_list_clears_hass_fields(hass: HomeAssistant, published: list[dict]) -> None:
    hass.states.async_set(NEXT_SYNC, "unknown", {"device_class": "timestamp"})
    await automation(hass, [])
    await reload(hass)
    assert the_list(published) == {"schema": 1, "fields": []}
    assert values(published) == {}


async def test_more_than_32_entities_are_cut_to_32(hass: HomeAssistant, published: list[dict]) -> None:
    hass.states.async_set(NEXT_SYNC, "unknown", {"device_class": "timestamp"})
    many = [f"sensor.s{i}" for i in range(40)]
    for e in many:
        hass.states.async_set(e, "1", {})
    await automation(hass, many)
    await reload(hass)
    assert [f["key"] for f in the_list(published)["fields"]] == [f"s{i}" for i in range(32)]
    assert len(values(published)) == 32


async def test_a_key_override_is_cleaned_to_the_display_rules(hass: HomeAssistant, published: list[dict]) -> None:
    entities(hass)
    hass.states.async_set(NEXT_SYNC, "unknown", {"device_class": "timestamp"})
    await automation(hass, ["sensor.outside_temperature", "sensor.temp"],
                     {"sensor.outside_temperature": {"key": "Out Side-Temp"}, "sensor.temp": {"key": "out_side_temp"}})
    await reload(hass)
    keys = [f["key"] for f in the_list(published)["fields"]]
    assert keys == ["out_side_temp", "out_side_temp_2"]


async def test_labels_and_units_are_cut_at_a_character(hass: HomeAssistant, published: list[dict]) -> None:
    """The display's sizes, 23 and 7 bytes, so 32 fields with long names still fit its buffer."""
    hass.states.async_set(NEXT_SYNC, "unknown", {"device_class": "timestamp"})
    hass.states.async_set("sensor.garden", "1", {"friendly_name": "Venkovní teplota na zahradě u plotu",
                                                 "unit_of_measurement": "µg/m³ x"})
    await automation(hass, ["sensor.garden"])
    await reload(hass)
    field = the_list(published)["fields"][0]
    assert field["label"] == "Venkovní teplota na za"  # 23 bytes: í takes two
    assert field["unit"] == "µg/m³"


async def test_the_list_at_start_waits_for_its_entities(hass: HomeAssistant, published: list[dict]) -> None:
    """At HA's start an integration may add its entities late: a list sent before they exist would make a number
    a text, with no unit, until the next save."""
    hass.states.async_set(NEXT_SYNC, "unknown", {"device_class": "timestamp"})
    await automation(hass, ["sensor.outside_temperature"])
    hass.bus.async_fire("homeassistant_started")
    for _ in range(20):  # the run waits for the entity; async_block_till_done would wait for the run
        await asyncio.sleep(0)
    assert not [c for c in published if c["topic"].endswith("/fields/ha")], "nothing before the entity exists"
    hass.states.async_set("sensor.outside_temperature", "12.5",
                          {"unit_of_measurement": "°C", "friendly_name": "Outside temperature"})
    await hass.async_block_till_done()
    field = the_list(published)["fields"][0]
    assert (field["kind"], field["unit"], field["label"]) == ("number", "°C", "Outside temperature")
    assert values(published) == {"outside_temperature": "12.5"}


async def test_an_override_that_is_not_a_number_is_left_out(hass: HomeAssistant, published: list[dict]) -> None:
    """A typo in one override costs that override, not the list and every value."""
    entities(hass)
    hass.states.async_set(NEXT_SYNC, "unknown", {"device_class": "timestamp"})
    await automation(hass, ["sensor.outside_temperature"],
                     {"sensor.outside_temperature": {"decimals": "one", "ttl_s": "a day", "label": "Out"}})
    await reload(hass)
    field = the_list(published)["fields"][0]
    assert field["label"] == "Out"
    assert "precision" not in field and "ttl_s" not in field
    assert values(published) == {"outside_temperature": "12.5"}


async def test_a_label_leaves_out_its_device_name(hass: HomeAssistant, published: list[dict]) -> None:
    """HA names an entity "<device> <entity>", and 23 bytes cut "Qingping Air Monitor Temperature" to "Qingping Air
    Monitor Te": the label is the entity's own part. One named as its device keeps the whole name."""
    hass.states.async_set(NEXT_SYNC, "unknown", {"device_class": "timestamp"})
    entry = MockConfigEntry(domain="qingping")
    entry.add_to_hass(hass)
    device = dr.async_get(hass).async_get_or_create(config_entry_id=entry.entry_id,
                                                    identifiers={("qingping", "aa")}, name="Qingping Air Monitor")
    reg = er.async_get(hass)
    for object_id, name in (("qingping_temperature", "Qingping Air Monitor Temperature"),
                            ("qingping_air_monitor", "Qingping Air Monitor")):
        reg.async_get_or_create("sensor", "qingping", object_id, suggested_object_id=object_id, device_id=device.id,
                                config_entry=entry)
        hass.states.async_set(f"sensor.{object_id}", "1", {"friendly_name": name})
    hass.states.async_set("sensor.loose", "1", {"friendly_name": "Qingping Air Monitor Outside"})  # no device
    await automation(hass, ["sensor.qingping_temperature", "sensor.qingping_air_monitor", "sensor.loose"])
    await reload(hass)
    labels = [f["label"] for f in the_list(published)["fields"]]
    assert labels == ["Temperature", "Qingping Air Monitor", "Qingping Air Monitor Ou"]
