"""Provide checked pin setup, power-good reads and power sequencing on verified X.

The pinned driver has no pre-shutdown callback. Compile a build-local copy.
Keep the installed library, voltage settings and both power checks intact.
"""
from hashlib import sha256
from pathlib import Path


def instrument(src):
    text = src.replace(b"\r\n", b"\n")
    if sha256(text).hexdigest() != "50ed5656c0b01a6258309de190185c23b01917ea18a1b68ee2f88a3cb0d6ec84":
        raise ValueError("Review the verified X timeout hook after updating FastEPD")
    # Keep buffers available on a failed expander setup. Block all upper
    # port writes (including later ioPinMode calls) until setup succeeds.
    cache = text.index(b"uint8_t ioRegs[24];")
    text = text[:cache] + b"static bool trmnlPanelPinsReady = false;\n" + text[cache:]
    for name in (b"bbepPCA9535PinMode", b"bbepPCA9535DigitalWrite"):
        pos = text.index(b"void " + name + b"(uint8_t pin,")
        pos = text.index(b"{\n", pos) + 2
        text = text[:pos] + b"    if (pin >= 8 && !trmnlPanelPinsReady) return;\n" + text[pos:]
    init = text.index(b"int EPDiyV7IOInit(void *pBBEP)\n{")
    head = text.index(b"    bbepPCA9535DigitalWrite(8, 0);", init)
    tail = text.index(b"    return BBEP_SUCCESS;", head)
    text = text[:head] + b"""    extern bool trmnlPanelInitPins(uint8_t &, uint8_t &);
    trmnlPanelPinsReady = trmnlPanelInitPins(ioRegs[3], ioRegs[7]);
""" + text[tail:]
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
        if (!trmnlPanelPinsReady || !trmnlPanelPrepare()) return BBEP_IO_ERROR;
""" + start_sequence)
    first = first.replace(power_up, b"""        extern bool trmnlPanelStandby();
        if (!trmnlPanelStandby()) {
            pState->pwr_on = 1;
            EPDiyV7EinkPower(pBBEP, 0);
            return BBEP_IO_ERROR;
        }
""" + power_up)
    first = first.replace(pin_wait, b"""        extern bool trmnlPanelReadyPin();
        while (millis() < iTimeout && !trmnlPanelReadyPin()) {
            extern void trmnlPanelSample();
            trmnlPanelSample();""")
    reg_read = b"""        u8Value = 0;
        while (millis() < iTimeout && ((u8Value & 0xfa) != 0xfa)) {
            bbepI2CReadRegister(0x68, TPS_REG_PG, &u8Value, 1); // read power good"""
    if middle.count(reg_read) != 1:
        raise ValueError("Unrecognized X register wait")
    first = first.replace(b"uint8_t u8Value = 0; // I/O bits for the PCA9535\n", b"")
    middle = middle.replace(reg_read, b"""        extern bool trmnlPanelReadyRegister();
        while (millis() < iTimeout && !trmnlPanelReadyRegister()) {""")
    sleep = b"        bbepPCA9535DigitalWrite(13, 0); // WAKEUP off"
    if last.count(sleep) != 1:
        raise ValueError("Unrecognized X shutdown sequence")
    last = last.replace(sleep, b"""        extern void trmnlPanelDischarge();
        trmnlPanelDischarge();
""" + sleep)
    last = last.replace(b"        pState->pwr_on = 0;", b"""        extern void trmnlPanelAsleep();
        trmnlPanelAsleep();
        pState->pwr_on = 0;""")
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
