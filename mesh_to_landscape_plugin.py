import unreal

material_name = "MI_terrain_terrain_la_escape"
resolution_x = 2049
resolution_y = 2049
unreal.HeightmapGeneratorBPLibrary.create_heightmap_from_selection_async(material_name, resolution_x, resolution_y)