"""Synthesize original placeholder sea, engine and combat sound assets (standard library only)."""
import math
from pathlib import Path
import random
import struct
import wave


RATE = 24000
OUTPUT = Path(__file__).resolve().parents[1] / "Assets" / "Audio"
OUTPUT.mkdir(parents=True, exist_ok=True)
RANDOM = random.Random(443190)


def export(name, duration, sample):
    count = int(RATE * duration)
    values = []
    low = 0.0
    for index in range(count):
        time = index / RATE
        noise = RANDOM.uniform(-1.0, 1.0)
        low = low * .96 + noise * .04
        values.append(sample(time, duration, noise, low))
    peak = max(abs(value) for value in values) or 1.0
    data = b"".join(struct.pack("<h", int(max(-1, min(1, value / peak * .88)) * 32767)) for value in values)
    with wave.open(str(OUTPUT / (name + ".wav")), "wb") as target:
        target.setnchannels(1)
        target.setsampwidth(2)
        target.setframerate(RATE)
        target.writeframes(data)


def ocean(time, duration, noise, low):
    # Integer periods keep the slowly changing surf envelope continuous at the loop seam.
    envelope = .38 + .20 * math.sin(2 * math.pi * time / duration) + .16 * math.sin(6 * math.pi * time / duration)
    return (low * 2.5 + noise * .055) * envelope


def engine(time, duration, noise, low):
    phase = 2 * math.pi * time
    pulse = .8 + .2 * math.sin(phase * 6)
    return pulse * (.33 * math.sin(phase * 38) + .14 * math.sin(phase * 76)
                    + .08 * math.sin(phase * 114) + low * .22)


def gun(time, duration, noise, low):
    attack = min(1, time / .003)
    body = math.sin(2 * math.pi * (55 * time - 4 * time * time)) * math.exp(-time * 3.4)
    crack = noise * math.exp(-time * 28)
    rumble = low * 4 * math.exp(-time * 1.9)
    echo = noise * math.exp(-max(0, time - .22) * 10) * (.3 if time > .22 else 0)
    return attack * (body * .6 + crack * .8 + rumble + echo) * max(0, 1 - time / duration)


def impact(time, duration, noise, low):
    transient = noise * math.exp(-time * 16)
    metal = sum(math.sin(2 * math.pi * frequency * time) * math.exp(-time * decay)
                for frequency, decay in ((147, 5), (431, 8), (783, 11))) * .13
    return min(1, time / .002) * (transient * .8 + metal + low * 3 * math.exp(-time * 2.8)) * max(0, 1 - time / duration)


def splash(time, duration, noise, low):
    rise = min(1, time / .06)
    main = (low * 3 + noise * .2) * math.exp(-time * 2)
    droplets = noise * max(0, math.sin(time * 47)) ** 8 * .12 * math.exp(-time)
    return rise * (main + droplets) * max(0, 1 - time / duration)


def hit_confirm(time, duration, noise, low):
    return math.sin(2 * math.pi * (880 * time - 300 * time * time)) * math.exp(-time * 20) * min(1, time / .005)


export("ocean", 12, ocean)
export("engine", 4, engine)
export("gun", 2.5, gun)
export("impact", 2.3, impact)
export("splash", 3, splash)
export("hit_confirm", .25, hit_confirm)
print("Generated six original sound effects in", OUTPUT)
