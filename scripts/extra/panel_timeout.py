"""Provide standby, sampling, timeout and discharge callbacks for the verified X.

The pinned driver has no pre-shutdown callback. Compile a build-local copy.
Keep the library, pin order, voltage settings and both power checks intact.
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
    start_sequence = b"        gpio_set_level((gpio_num_t)pState->panelDef.ioSPV, 1);"
    power_up = b"        bbepPCA9535DigitalWrite(11, 1); // PWRUP on"
    pin_wait = b"        while (millis() < iTimeout && !(bbepPCA9535DigitalRead(14))) { // CFG_PIN_PWRGOOD"
    if first.count(start_sequence) != 1 or first.count(power_up) != 1 or first.count(pin_wait) != 1:
        raise ValueError("Unrecognized X control sequence")
    # After the already-powered fast path, before *any* panel pin rises.
    first = first.replace(start_sequence, b"""        extern bool trmnlPanelPrepare();
        if (!trmnlPanelPrepare()) return BBEP_IO_ERROR;
""" + start_sequence)
    first = first.replace(power_up, b"""        extern bool trmnlPanelStandby();
        if (!trmnlPanelStandby()) {
            pState->pwr_on = 1;
            EPDiyV7EinkPower(pBBEP, 0);
            return BBEP_IO_ERROR;
        }
""" + power_up)
    first = first.replace(pin_wait, pin_wait + b"""
            extern void trmnlPanelSample();
            trmnlPanelSample();""")
    sleep = b"        bbepPCA9535DigitalWrite(13, 0); // WAKEUP off"
    if last.count(sleep) != 1:
        raise ValueError("Unrecognized X shutdown sequence")
    last = last.replace(sleep, b"""        extern void trmnlPanelDischarge();
        trmnlPanelDischarge();
""" + sleep)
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
