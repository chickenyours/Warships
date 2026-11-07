"""Refresh ocean and island materials after a visual-tuning change."""
from pathlib import Path
import runpy
import unreal


TOOLS = Path(__file__).resolve().parent
builders = runpy.run_path(str(TOOLS / "bootstrap_scene.py"), run_name="warships_environment_builders")
builders["build_ocean"]()
builders["build_island"]()
runpy.run_path(str(TOOLS / "connect_source_ocean.py"), run_name="__main__")
unreal.log("WARSHIPS_ENVIRONMENT_REFRESH_COMPLETE")
