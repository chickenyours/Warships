"""Rebuild the source-capture water assets without changing the map."""
from pathlib import Path
import runpy
import sys

import unreal


tools = Path(__file__).resolve().parent
for script in ("build_source_clouds.py", "build_source_sky.py", "build_source_tonemap.py", "build_reference_water.py"):
    runpy.run_path(str(tools / script), run_name="__main__")
sys.argv.append("--ocean-only")
runpy.run_path(str(tools / "build_fft_materials.py"), run_name="__main__")
unreal.log("WARSHIPS_SCREENSHOT_WATER_READY")
