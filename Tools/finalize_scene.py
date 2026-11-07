import runpy
from pathlib import Path
import unreal

runpy.run_path(str(Path(__file__).resolve().parent / 'connect_source_ocean.py'), run_name='__main__')
levels = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
levels.load_level('/Game/Maps/Archipelago')
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
if not any(isinstance(actor, unreal.PlayerStart) for actor in actors.get_all_level_actors()):
    actors.spawn_actor_from_class(unreal.PlayerStart, unreal.Vector(-110000, -80000, 2000))
levels.save_current_level()
definition = unreal.load_asset('/Game/Naval/DA_Gneisenau')
definition.set_editor_property('shell_drag', 0.000024)
unreal.EditorAssetLibrary.save_loaded_asset(definition)
unreal.log('WARSHIPS_SCENE_READY')
