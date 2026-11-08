"""Refresh the ocean material from checked-in shader sources before packaging."""
from pathlib import Path
import runpy
import sys

import unreal


runpy.run_path(str(Path(__file__).with_name("build_reference_water.py")), run_name="__main__")
sys.argv.append("--ocean-only")
runpy.run_path(str(Path(__file__).with_name("build_fft_materials.py")), run_name="__main__")
unreal.log("WARSHIPS_TACTICAL_WATER_READY")
