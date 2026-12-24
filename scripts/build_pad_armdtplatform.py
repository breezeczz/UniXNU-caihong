#!/usr/bin/env python3
"""Build the OPD2404 ArmDTPlatform overlay (PR #4 USB host power tree) with the existing archive recipe."""
import os
from pathlib import Path
import shutil
import sys


tree = Path(__file__).resolve().parents[1]
device = Path(os.environ["UNIXNU_DEVICE"])
driver = tree / "drivers/ArmDTPlatform"
overlay = tree / "build/opd2404-armdtplatform"
overlay.mkdir(parents=True, exist_ok=True)

src = (driver / "ArmDTPlatform.cpp").read_text()
shutil.copyfile(device / "package/ArmDTPowerTree.h", overlay / "ArmDTPowerTree.h")

replacements = {
    "#include <pexpert/pexpert.h>\n":
        '#include <pexpert/pexpert.h>\n#include "ArmDTPowerTree.h"\n',
    "volatile uint32_t armdt_platform_device_count = 0;\n":
        "volatile uint32_t armdt_platform_device_count = 0;\n"
        "// 1 when USB host devices get the power parent the hardware gives them. Drivers may read it instead of holding their devices on.\n"
        "volatile uint32_t armdt_platform_pm_tree = 1;\n",
    "  void setGMTTimeOfDay (long secs) override;\n":
        "  void setGMTTimeOfDay (long secs) override;\n"
        "  void PMRegisterDevice (IOService *nub, IOService *device) override;\n",
    "// Serialized empty name lists: XNU's processTopLevel() treats a null pointer\n":
        "// platform-pm-tree=0 puts every device back below the root domain.\n"
        "void\n"
        "ArmDTPlatform::PMRegisterDevice (IOService *nub, IOService *device)\n"
        "{\n"
        "  if (armdt_platform_pm_tree != 0 && device != nullptr && armdt_attach_power_child (nub, device)) {\n"
        "    return;\n"
        "  }\n"
        "  IODTPlatformExpert::PMRegisterDevice (nub, device);\n"
        "}\n\n"
        "// Serialized empty name lists: XNU's processTopLevel() treats a null pointer\n",
    '  unsigned platformStage = 0;\n':
        '  unsigned powerTree = 1;\n'
        '  PE_parse_boot_argn ("platform-pm-tree", &powerTree, sizeof (powerTree));\n'
        '  armdt_platform_pm_tree = powerTree != 0;\n'
        '  unsigned platformStage = 0;\n',
}
for old, new in replacements.items():
    if src.count(old) != 1:
        raise SystemExit(f"Review the changed ArmDTPlatform.cpp anchor: {old!r}")
    src = src.replace(old, new, 1)
(overlay / "ArmDTPlatform.cpp").write_text(src)

recipe_path = tree / "scripts/build-arm-driver.py"
recipe = recipe_path.read_text()
original_source = "source = ROOT / 'drivers' / directory / filename"
if recipe.count(original_source) != 1:
    raise SystemExit("Review the ArmDTPlatform archive recipe source selection")
recipe = recipe.replace(original_source, f"source = Path({str(overlay / 'ArmDTPlatform.cpp')!r})")
sys.argv = [str(recipe_path), "ArmDTPlatform"]
exec(compile(recipe, str(recipe_path), "exec"), {"__file__": str(recipe_path), "__name__": "__main__"})
