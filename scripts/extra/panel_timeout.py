"""Observe the X power controller before FastEPD drops WAKEUP on timeout.

The pinned driver has no pre-shutdown callback. Compile a build-local copy
with two notifications. Leave the dependency, pin sequence, voltage settings,
power checks, error returns and immediate shutdown paths intact.
"""
from hashlib import sha256
from pathlib import Path


def instrument(src):
    text = src.replace(b"\r\n", b"\n")
    if sha256(text).hexdigest() != "50ed5656c0b01a6258309de190185c23b01917ea18a1b68ee2f88a3cb0d6ec84":
        raise ValueError("Review the verified X timeout hook after updating FastEPD")
    trigger = b"            pState->pwr_on = 1; // force everything off"
    start = text.index(b"int EPDiyV7EinkPower(void *pBBEP, int bOn)\n{")
    end = text.index(b"} /* EPDiyV7EinkPower() */", start)
    first, middle, last = text[start:end].split(trigger)
    hook = b"            extern void trmnlPanelTimeout(bool);\n            trmnlPanelTimeout("
    return (text[:start] + first + hook + b"false);\n" + trigger +
            middle + hook + b"true);\n" + trigger + last + text[end:])


def observe_x_timeout(env, node):
    source = Path(node.srcnode().get_abspath())
    output = Path(env.subst("$BUILD_DIR")) / "panel_driver"
    output.mkdir(parents=True, exist_ok=True)
    for name, data in [("FastEPD.cpp", source.read_bytes()),
                       ("FastEPD.inl", instrument(source.with_suffix(".inl").read_bytes()))]:
        path = output / name
        if not path.exists() or path.read_bytes() != data:
            path.write_bytes(data)
    return env.File(str(output / "FastEPD.cpp"))


if "Import" in globals():
    Import("env")
    env.AddBuildMiddleware(observe_x_timeout, "*FastEPD.cpp")
