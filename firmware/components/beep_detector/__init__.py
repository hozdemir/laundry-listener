"""Detects end-of-cycle beeps and melodies of household machines."""

from esphome import automation
import esphome.codegen as cg
from esphome.components import microphone, text_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_FREQUENCY,
    CONF_ID,
    CONF_MAX_DURATION,
    CONF_MICROPHONE,
    CONF_MIN_LEVEL,
    CONF_NAME,
    PLATFORM_ESP32,
)

AUTO_LOAD = ["audio", "text_sensor"]
DEPENDENCIES = ["microphone"]
CODEOWNERS = ["@hozdemir"]

CONF_BEEPS = "beeps"
CONF_COOLDOWN = "cooldown"
CONF_FRAME_SIZE = "frame_size"
CONF_LEARNED_SIGNAL = "learned_signal"
CONF_MAX_GAP = "max_gap"
CONF_MIN_DURATION = "min_duration"
CONF_MIN_SNR = "min_snr"
CONF_NEAR_MISS = "near_miss"
CONF_NOTES = "notes"
CONF_ON_DETECTED = "on_detected"
CONF_PROFILES = "profiles"
CONF_RELEASE_FRAMES = "release_frames"
CONF_SUMMARY = "summary"
CONF_TONALITY = "tonality"

SAMPLE_RATE = 16000
MAX_CHANNELS = 32  # beep::MAX_CHANNELS
MIN_FREQUENCY = 200.0

beep_detector_ns = cg.esphome_ns.namespace("beep_detector")
BeepDetector = beep_detector_ns.class_("BeepDetector", cg.Component)
DetectedTrigger = automation.Trigger.template()

NOTE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_FREQUENCY): cv.frequency,
        cv.Required(CONF_MIN_DURATION): cv.positive_time_period_milliseconds,
        cv.Required(CONF_MAX_DURATION): cv.positive_time_period_milliseconds,
    }
)


def _validate_note(note):
    if note[CONF_MIN_DURATION] > note[CONF_MAX_DURATION]:
        raise cv.Invalid(f"{CONF_MIN_DURATION} must not exceed {CONF_MAX_DURATION}")
    max_freq = SAMPLE_RATE / 2 - SAMPLE_RATE / 64
    if not MIN_FREQUENCY <= note[CONF_FREQUENCY] <= max_freq:
        raise cv.Invalid(
            f"{CONF_FREQUENCY} must be between {MIN_FREQUENCY:.0f} and {max_freq:.0f} Hz"
        )
    return note


def _expand_shorthand(profile):
    """Turn `frequency` + `beeps` into `notes`, so C++ only knows notes."""
    if CONF_NOTES in profile:
        return profile
    profile = dict(profile)
    note = {
        key: profile.pop(key)
        for key in (CONF_FREQUENCY, CONF_MIN_DURATION, CONF_MAX_DURATION)
    }
    _validate_note(note)
    profile[CONF_NOTES] = [dict(note) for _ in range(profile.pop(CONF_BEEPS, 1))]
    return profile


PROFILE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(DetectedTrigger),
            cv.Required(CONF_NAME): cv.string_strict,
            cv.Optional(CONF_FREQUENCY): cv.frequency,
            cv.Optional(CONF_BEEPS): cv.int_range(min=1, max=32),
            cv.Optional(CONF_MIN_DURATION): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_MAX_DURATION): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_NOTES): cv.All(
                cv.ensure_list(cv.All(NOTE_SCHEMA, _validate_note)), cv.Length(min=1)
            ),
            cv.Optional(CONF_MAX_GAP, default="1500ms"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_COOLDOWN, default="10min"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_ON_DETECTED): automation.validate_automation({}),
            # The notes in use and whether they were learned on the device.
            cv.Optional(CONF_SUMMARY): text_sensor.text_sensor_schema(
                icon="mdi:music-note", entity_category="diagnostic"
            ),
        }
    ),
    cv.has_exactly_one_key(CONF_FREQUENCY, CONF_NOTES),
    cv.has_at_most_one_key(CONF_BEEPS, CONF_NOTES),
    cv.has_none_or_all_keys(CONF_FREQUENCY, CONF_MIN_DURATION, CONF_MAX_DURATION),
    _expand_shorthand,
)


def _validate_names(config):
    """Learned profiles are stored under the profile's name."""
    names = [p[CONF_NAME] for p in config[CONF_PROFILES]]
    for name in names:
        if names.count(name) > 1:
            raise cv.Invalid(f"Profile name '{name}' is used twice; names must be unique")
    return config


def _validate_frequencies(config):
    """Each distinct frequency gets one Goertzel bin; neighbours must not share it."""
    bin_hz = SAMPLE_RATE / config[CONF_FRAME_SIZE]
    freqs = sorted(
        {note[CONF_FREQUENCY] for p in config[CONF_PROFILES] for note in p[CONF_NOTES]}
    )
    if len(freqs) > MAX_CHANNELS:
        raise cv.Invalid(f"At most {MAX_CHANNELS} distinct frequencies are supported")
    for low, high in zip(freqs, freqs[1:]):
        if high - low < bin_hz:
            raise cv.Invalid(
                f"Frequencies {low:g} Hz and {high:g} Hz are closer than one bin "
                f"({bin_hz:g} Hz at frame_size {config[CONF_FRAME_SIZE]}). "
                "Use the same frequency for both or move them apart."
            )
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(BeepDetector),
            cv.Optional(CONF_MICROPHONE, default={}): microphone.microphone_source_schema(
                min_bits_per_sample=16, max_bits_per_sample=16
            ),
            cv.Optional(CONF_FRAME_SIZE, default=256): cv.int_range(min=64, max=1024),
            # -70 dBFS RMS is about 50 dB SPL on an INMP441 (-26 dBFS at 94 dB SPL):
            # 20 dB above the mic's own noise, well below a beep a few metres away.
            cv.Optional(CONF_MIN_LEVEL, default=-70.0): cv.All(
                cv.decibel, cv.Range(min=-96.0, max=0.0)
            ),
            cv.Optional(CONF_TONALITY, default=0.3): cv.percentage,
            # Experimental, off by default: a tone this far above its frequency's
            # own noise floor also counts. Next to a real washer the splashing
            # of the wash passed for notes at 10 dB.
            cv.Optional(CONF_MIN_SNR, default=0.0): cv.All(
                cv.decibel, cv.Range(min=0.0, max=40.0)
            ),
            cv.Optional(CONF_RELEASE_FRAMES, default=2): cv.int_range(min=0, max=20),
            cv.Required(CONF_PROFILES): cv.All(
                cv.ensure_list(PROFILE_SCHEMA), cv.Length(min=1)
            ),
            # In learn mode: the last signal heard, as the profile it would become.
            cv.Optional(CONF_LEARNED_SIGNAL): text_sensor.text_sensor_schema(
                icon="mdi:ear-hearing", entity_category="diagnostic"
            ),
            # The last signal that started to match a profile and then broke
            # off, with why, such as "Washer: note 2 of 2 lasted 20 ms, ...".
            cv.Optional(CONF_NEAR_MISS): text_sensor.text_sensor_schema(
                icon="mdi:ear-hearing-off", entity_category="diagnostic"
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _validate_names,
    _validate_frequencies,
    cv.only_on([PLATFORM_ESP32]),
)

FINAL_VALIDATE_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_MICROPHONE): microphone.final_validate_microphone_source_schema(
            "beep_detector", sample_rate=SAMPLE_RATE
        ),
    },
    extra=cv.ALLOW_EXTRA,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    mic_source = await microphone.microphone_source_to_code(config[CONF_MICROPHONE])
    cg.add(var.set_microphone_source(mic_source))
    cg.add(var.set_frame_size(config[CONF_FRAME_SIZE]))
    cg.add(var.set_min_level(config[CONF_MIN_LEVEL]))
    cg.add(var.set_tonality(config[CONF_TONALITY]))
    cg.add(var.set_min_snr(config[CONF_MIN_SNR]))
    cg.add(var.set_release_frames(config[CONF_RELEASE_FRAMES]))
    if CONF_LEARNED_SIGNAL in config:
        sens = await text_sensor.new_text_sensor(config[CONF_LEARNED_SIGNAL])
        cg.add(var.set_learned_sensor(sens))
    if CONF_NEAR_MISS in config:
        sens = await text_sensor.new_text_sensor(config[CONF_NEAR_MISS])
        cg.add(var.set_near_miss_sensor(sens))

    for profile in config[CONF_PROFILES]:
        trigger = cg.new_Pvariable(profile[CONF_ID])
        cg.add(
            var.add_profile(
                profile[CONF_NAME],
                profile[CONF_MAX_GAP].total_milliseconds,
                profile[CONF_COOLDOWN].total_milliseconds,
                trigger,
            )
        )
        for note in profile[CONF_NOTES]:
            cg.add(
                var.add_note(
                    note[CONF_FREQUENCY],
                    note[CONF_MIN_DURATION].total_milliseconds,
                    note[CONF_MAX_DURATION].total_milliseconds,
                )
            )
        if CONF_SUMMARY in profile:
            sens = await text_sensor.new_text_sensor(profile[CONF_SUMMARY])
            cg.add(var.set_profile_sensor(sens))
        for conf in profile.get(CONF_ON_DETECTED, []):
            await automation.build_automation(trigger, [], conf)
