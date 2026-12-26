# Detail tools

Eyes, eyelashes, teeth, face markers, hands, feet, nails, fabric and the guide-groom additions. Each tool has a panel for
the mouse and a typed command for the bridge and the AI agent, and both run the same code
(`app/src/DetailOps.cpp`; panels in `app/src/detail_ui.inl`; agent tools in `agent/src/tools/catalog.ts`). Ids, ranges and
presets come from one table per tool, listed by `cmd.catalog` under `detail`.

| Tool | Where in the editor | Command | Agent tool |
|---|---|---|---|
| Live eyes: off, idle, follow the pointer | Eyes tab, Feature > Eyes | `face.eye_motion` | `face.eye_motion` |
| Gaze pad, lids, cheeks | same | `face.rig` | `face.control` |
| Eyelashes: styles, length, curl, dye | same | `face.lashes` | `face.eyelashes` |
| Teeth chart, tooth shape | Feature > Teeth | `face.morph` (`teeth.*`) | `character.set_morph` |
| Inspect / smile / laugh preview, smile style | Feature > Teeth, Mouth | `face.smile` | `face.smile_style` |
| Face markers in millimetres | Feature editor, on the face | `face.markers` | `face.list_markers`, `face.edit_marker` |
| Hands and feet: shape, pose, measures | Pose tab, Body > Detail | `body.hand`, `body.foot` | `body.hands`, `body.feet` |
| Nails | same, Nails | `body.nails` | `body.nails` |
| Fabric for the whole garment or one region | Wardrobe > material | `fabric.set`, `fabric.state` | `garment.set_fabric_look`, `garment.fabric_state` |
| Hair brushes grab, part, pinch, scissors; pinned guides; tint | Hair > Guide groom | `groom.guide.sculpt`, `groom.guide.pin`, `groom.tint.*` | `groom.guides`, `groom.tint` |
| Height ruler | Render tab | `view.ruler` | `render.height_ruler` |

## Rules the code keeps

- **A look is not a pose.** Idle eyes, following eyes and the mouth previews are laid over the pose only while the mesh is
  evaluated (`LivePoseScope`). The saved pose, undo, the timeline and exports never see them. "Use as expression" is the
  one way from a smile preview into the pose.
- **Wrong input changes nothing.** A command checks every value first and then applies all of them.
- **Fabric is a layer over the garment.** `BodySystem::fabric` keeps what the user chose per garment and region. The garment
  engine may rebuild its own material without losing it. It changes the look only; how the cloth hangs is the garment's physics.
- **Teeth are 32 closed shells of equal size** in the head mesh, upper row first, each row from the character's right. The
  single-tooth shapes (`AnatomyController::shapeSingleTeeth`), the chart and the handles all count on that order.
- **Markers move the mesh sculpt layer.** Undo, projects and export work as for the sculpt brushes. Pinned and added markers
  are saved in the project (`face_markers`).
- Saved hand and foot poses belong to the user, not to a project: `cache/limb_poses.json`.

## Where the ideas come from

The list of tools was drawn up after looking at the Humanoit editor (MIT code). No code, shaders or assets were taken from it.
