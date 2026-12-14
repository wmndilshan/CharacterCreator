# Body and motion (not redistributable)

| File | Origin |
|---|---|
| `smpl/*.bin` | SMPL neutral model exported to flat binaries. SMPL Model License, non-commercial: https://smpl.is.tue.mpg.de |
| `weights_sameframe_fp16.bin` | ZD-ECN corrective network weights, trained on SMPL meshes |
| `cmu_walk_f32.bin` | CMU walk fitted to SMPL through SURREAL (non-commercial) |
| `motion_dance_mp_*` | dance motion graph made with `pipeline/video_to_motion_graph.py` from a video |

Register for SMPL and export `v_template`, `shapedirs` (10), `posedirs`, `J_regressor`, `weights`, `kintree_table` and
`faces` as little-endian `f32`, `u16` and `i32` binaries with the names above. To make your own motions, run
`pipeline/video_to_motion_graph.py <video>`.
