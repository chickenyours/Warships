import runpy
from pathlib import Path

directory = Path(__file__).resolve().parent
runpy.run_path(str(directory / "bootstrap_scene.py"), run_name="__main__")
runpy.run_path(str(directory / "import_ship.py"), run_name="__main__")
runpy.run_path(str(directory / "connect_source_ocean.py"), run_name="__main__")
