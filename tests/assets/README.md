# Test assets

The tests check the loaders against files real tools wrote, so the conventions are read off those files instead
of assumed.

| File | What it is | Where it comes from |
|---|---|---|
| `suzanne.obj` | Suzanne, Blender's monkey head, with UVs and smooth normals | Exported from Blender 5.0.1 with its OBJ exporter. Suzanne is one of Blender's built-in primitives. |
| `trenchbroom_box.map` | Six face lines of one box brush | Copied from the sample map TrenchBroom ships with its Neverball game profile (`games/Neverball/initial_neverball_map.map`), as a reference for which way the plane points run. The file's own comment says more. |

`examples/assets/showcase.map` was made for R3D and is under the project's license.

The IQM sample the tests can also use (`mrfixit.iqm`) is not included; see the main README.
