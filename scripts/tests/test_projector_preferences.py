"""Check production projector settings/XUI/lifecycle wiring without a viewer launch."""
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET
from test_camera_smoothing import function

ROOT = Path(__file__).resolve().parents[2]
SETTINGS = "indra/newview/app_settings/settings.xml"
UI = "indra/newview/skins/default/xui/en/panel_preferences_graphics1.xml"
PREFS = "indra/newview/llfloaterpreference.cpp"
EXPECTED = {
    "RenderProjectorShadowCount": ("S32", 2, 0, 8),
    "RenderProjectorShadowResolution": ("S32", 2048, 0, 8192),
    "RenderProjectorShadowAutoResolution": ("Boolean", 1, 0, 1),
    "RenderProjectorShadowMemoryMB": ("S32", 64, 1, 1024),
}

def mapping(node):
    items = list(node)
    return {items[i].text: items[i+1] for i in range(0, len(items), 2)}

def check():
    settings = mapping(ET.parse(ROOT / SETTINGS).getroot().find("map"))
    ui = ET.parse(ROOT / UI).getroot()
    panel = ui.find(".//panel[@name='graphics_projector_shadows_panel']")
    assert panel is not None
    names = [v.get("name") for v in panel if v.get("name")]
    assert len(names) == len(set(names))
    signals = (ROOT / "indra/newview/llviewercontrol.cpp").read_text(encoding="utf-8")
    allowlist = (ROOT / "indra/newview/llviewerautomation_settings.inc").read_text(encoding="utf-8")
    defaults = function(PREFS, "void LLPanelPreferenceGraphics::setHardwareDefaults(")
    draw = function(PREFS, "void LLPanelPreferenceGraphics::draw()")
    for name, (kind, default, minimum, maximum) in EXPECTED.items():
        config = mapping(settings[name])
        assert config["Type"].text == kind and int(config["Value"].text) == default
        assert int(config["Persist"].text) == 1
        widgets = ui.findall(f".//*[@control_name='{name}']")
        assert len(widgets) == 1 and widgets[0] in list(panel)
        widget = widgets[0]
        if widget.tag in ("slider", "spinner"):
            assert float(widget.get("min_val")) == minimum and float(widget.get("max_val")) == maximum
        elif widget.tag == "combo_box":
            choices = [int(v.get("value")) for v in widget.findall("combo_box.item")]
            assert min(choices) == minimum and max(choices) == maximum and default in choices
        assert f'"{name}", handleShadowsResized' in signals
        assert re.search(r'"' + name + r'", \{' + str(minimum) + r', ' + str(maximum) + r'\}', allowlist)
        assert name in defaults and f'getChildView("{name}")->setEnabled(' in draw
    callback = panel.find("button/button.commit_callback")
    assert callback.get("function") == "Pref.GraphicsCategoryDefaults"
    assert callback.get("parameter") == panel.get("name")
    # Shared preference traversal includes nested tab controls in presets, Default and Cancel.
    for signature in ("void LLFloaterPreference::getControlNames(",
                      "void LLFloaterPreference::resetGraphicsCategory(",
                      "void LLPanelPreference::saveSettings()"):
        body = function(PREFS, signature)
        assert "getChildList()" in body and "getControlVariable()" in body
    assert "control->set(ctrl_value)" in function(PREFS, "void LLPanelPreference::cancel(")
    assert "resetToDefault(true)" in function(PREFS, "void LLFloaterPreference::resetGraphicsCategory(")
    assert "instance->getControlNames(name_list)" in function("indra/newview/llpresetsmanager.cpp", "bool LLPresetsManager::savePreset(")
    assert "gSavedSettings.loadFromFile(full_path, false, true)" in function("indra/newview/llpresetsmanager.cpp", "void LLPresetsManager::loadPreset(")
    for widget in panel:
        if "left" in widget.attrib:
            assert 0 <= int(widget.get("left")) and int(widget.get("left")) + int(widget.get("width")) <= int(panel.get("width"))
            assert 0 <= int(widget.get("top")) and int(widget.get("top")) + int(widget.get("height")) <= int(panel.get("height"))
    if "--staged" in sys.argv:
        release = ROOT / "build-vc170-64/newview/Release"
        for source, target in ((SETTINGS, "app_settings/settings.xml"), (UI, "skins/default/xui/en/panel_preferences_graphics1.xml")):
            assert (ROOT / source).read_bytes() == (release / target).read_bytes(), target
    print("PASS: saved defaults/ranges, single XUI bindings, resize/MCP wiring, shared preset/Default/Cancel traversal and panel bounds" + (", staged resources" if "--staged" in sys.argv else ""))

if __name__ == "__main__":
    check()
