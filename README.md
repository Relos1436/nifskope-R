# NifSkope 2.0.dev11

> ### ⚙ NifSkope R — a fork tailored to collision work
>
> This build adds three things stock NifSkope cannot do:
>
> 1. **Editing Havok collision shapes from the keyboard.** Capsules, cylinders, boxes and transform shapes resized, moved and rotated in exact repeatable steps.
> 2. **Collision built from part of a mesh.** Paint the blade, or the guard, or the grip, and turn just those faces into a convex hull — without splitting the mesh.
> 3. **Headless NIF commands** for zeroing an effect shader's emission and removing a named branch — editing meshes with no window open, which is what lets an AI assistant do it for you.
>
> Everything else is upstream NifSkope, untouched.
>
> **[⬇ Download a build](https://github.com/Relos1436/nifskope-R/releases/latest)** · **[→ What this fork adds](#nifskope-r--collision-editing-and-headless-nif-commands)**

NifSkope is a tool for opening and editing the NetImmerse file format (NIF). NIF is used by video games such as Morrowind, Oblivion, Skyrim, Fallout 3/NV/4/76, Starfield, Civilization IV, and more.

---

## NifSkope R — collision editing and headless NIF commands

**This repository is a fork of [fo76utils/nifskope](https://github.com/fo76utils/nifskope), branched from `develop` at `3797c89`.** It adds:

* **Keyboard editing of Havok collision shapes** — radius, length, box extents, translation and rotation, in exact repeatable steps, on blocks upstream's drag transforms refuse outright.
* **Painting a region of a mesh and building one hull from it**, so a blade, a guard and a grip each get their own collision without the mesh being split.
* **Fitting a capsule to a painted region**, for the hafts and grips that should never be a hull — with the radius inscribed rather than enclosing, so the capsule stays inside the handle.
* **Moving a convex hull as a unit** — translate, turn and scale a finished hull, which until now could not be edited at all once it existed.
* **Mirroring and duplicating a hull** from the right-click menu, so a symmetric pair is built once and reflected rather than fitted twice.
* **A right-click conversion from `bhkCylinderShape` to a convex hull**, so a cylinder can be used as an editing guide and still ship as something the engine supports.
* **Collision you can see while you work** — existing shapes drawn light blue and see-through while painting, so what is already covered reads at a glance.
* **Diagnostics that write themselves** — one timestamped line per hull generation, and a progress dialog for the decomposition that names its stage and can be cancelled.
* **Three headless command-line operations**, for editing meshes with no window open.

Everything else below this section is upstream's own README, unchanged.

Branches:

* [`acp-collision-nudge`](https://github.com/Relos1436/nifskope-R/tree/acp-collision-nudge) — the default. Collision editing, with the headless commands merged in, so one build has both.
* [`cli-headless-ops`](https://github.com/Relos1436/nifskope-R/tree/cli-headless-ops) — the headless commands alone, branched off `develop`.
* `develop` — kept matching upstream so their changes merge cleanly.

### Download

Portable Windows x64 builds are on the [Releases](https://github.com/Relos1436/nifskope-R/releases) page. Unzip anywhere and run `NifSkopeR.exe` — nothing is installed, and it does not interfere with an existing NifSkope install. The exe is unsigned, so SmartScreen will warn on first run.

These are **alpha** builds: hand-tested during development, with no automated test coverage. Back up NIFs before editing them.

#### What is new in ALPHA 14

* **A convex hull can be moved as a unit** — **X/Y/Z** to translate, **Shift + X/Y/Z** to turn about its own centroid, **S** to scale about it. Converting a cylinder to a hull used to be the last edit that shape could ever receive.
* **Mirror Hull Across X / Y / Z** and **Duplicate Hull**, on the Havok page of the right-click menu for any `bhkConvexVerticesShape`. Mirror adds the reflection beside the original, so a crossguard is built once and reflected.
* **Create Capsule from Selection**, beside the hull version. The axis is fitted to the painted cloud; the radius is the largest that stays *inside* the painted surface, and the dialog shows the smallest, median and largest distance so a stray vertex near the axis is visible rather than silent.

**One new key: `S`.** It scales a hull while one is selected and is camera-back the rest of the time, the same trade `W` already makes.

Since ALPHA 11, also:

* **Two crashes fixed** in hull generation, both heap corruption that killed NifSkope minutes after the generation that caused it — a `Shape` written after the scene had freed it, and a NaN hull vertex that left a vertex merge indexing out of bounds. The second is upstream's, and reachable without painting anything.
* **A painted selection survives the hull built from it**, and the scene rebuild that writing a hull causes. It clears on **Esc** or **Havok → Clear Painted Selection**, and nothing else.
* **Existing collision is drawn light blue and see-through** while region select is on, whether or not Show Collision is enabled.
* **CoACD runs on a worker thread**, behind a progress dialog that names the stage it is in — read out of CoACD's own log, which the wrapper used to discard — counts the seconds, and offers Cancel. Its warnings now surface too, including the one explaining why you got more hulls than you asked for.
* **Every generation appends a timestamped line to `acp-log.txt`** beside the executable, and prints it to the Messages window: input and output counts, milliseconds per stage, and the settings that produced them.
* **`Reorder blocks on save`**, a new option under Settings → General → NIF, off by default.
* Upstream's *"combine into a list shape, or replace?"* question is gone; **Replace Existing Collision Shapes** is the single control over it.

Everything in that second list is behaviour, display and diagnostics rather than new keys.

### Why

Upstream's mouse-drag transforms — hold **I**, **O**, **J** or **K** and drag — work on meshes and `NiNode`s, but never on collision. `GLView::transformItem` accepts only `BSGeometry`, `BSTriShape`, `NiNode` and `NiTriBasedGeom`, and no `bhk` type is one of those, so the drag silently does nothing. They also need the viewport to hold keyboard focus, which is normally granted by clicking the shape — and viewport picking selects geometry, never collision.

This fork exists for VR weapon collision work, where shapes are adjusted against the mesh by small amounts, repeatedly, and judged by eye. Arrow keys with a fixed step are exact and repeatable in a way dragging is not.

### Controls

Select the collision block in the **Block List** first, then hold a modifier and tap the arrow keys. Up/Right increases, Down/Left decreases. The keys work wherever focus is — Block List, Block Details or viewport.

| hold | effect | block | step per tap |
|---|---|---|---|
| **R** | radius | `bhkCapsuleShape`, `bhkCylinderShape` | 0.0001 |
| **L** | length, both ends | `bhkCapsuleShape`, `bhkCylinderShape` | 0.0001 per end |
| **Shift + L** | length, first end only (`First Point` / `Vertex A`) | `bhkCapsuleShape`, `bhkCylinderShape` | 0.0001 |
| **Ctrl + L** | length, second end only (`Second Point` / `Vertex B`) | `bhkCapsuleShape`, `bhkCylinderShape` | 0.0001 |
| **W / L / H** | `Dimensions` X / Y / Z (half-extents) | `bhkBoxShape` | 0.0001 per side |
| **X / Y / Z** | translate along that axis | transform shapes, capsules, rigid bodies (cylinders below) | 0.0001 |
| **Shift + X / Y / Z** | rotate about that axis | transform shapes, capsules, rigid bodies — **not** cylinders | 0.01° |

#### Cylinders

A `bhkCylinderShape` shares **R** and **L** with a capsule, but its position is edited per vertex rather than as a whole. `Vertex A` and `Vertex B` are `Vector4`, and all four components are reachable:

| hold | effect |
|---|---|
| **X / Y / Z / W** | that component of **both** vertices |
| **Shift + X / Y / Z / W** | `Vertex A` only |
| **Alt + X / Y / Z / W** | `Vertex B` only |

**W** means the fourth component only while a cylinder is selected; with a box selected it is still the width key, and with neither it is still camera-forward.

Two consequences worth knowing:

* **A cylinder has no rotate key.** Shift means "Vertex A" here, so it cannot also mean "rotate". Capsules, transform shapes and rigid bodies still rotate with **Shift + X / Y / Z**.
* **Alt, not Ctrl, carries `Vertex B`.** Ctrl+X, Ctrl+Y and Ctrl+Z are Cut, Redo and Undo, and binding those shadowed all three. Alt+X/Y/Z/W are not NifSkope accelerators, and a bare Alt still opens the menu bar as usual.

Holding an arrow past 0.35 s ramps the rate, up to a cap. Every edit clamps, so a radius, half-extent or length can never reach zero or invert.

The step applies to the **raw field value as shown in Block Details**, not to world units — those fields are Havok units, 1/69.99125 of world scale. Editing the displayed number directly means there is no conversion to get wrong.

#### Converting a cylinder to a convex hull

Bethesda's games do not use `bhkCylinderShape`, so a cylinder makes a good editing guide but is not safe to ship. Position one with the keys above, then **right-click the block → Havok → Convert Cylinder to Convex Hull**. A `bhkConvexVerticesShape` of the same axis, length and diameter takes its place, and the cylinder block is deleted.

| setting | default | range |
|---|---|---|
| **Sides** | 16 | 6–64 |
| **Collision Radius** | 0.001 | 0.0–0.5 |

Both are remembered between runs under `Spells/Havok/Convert Cylinder to Convex Hull`. They are global rather than per file — change `Sides` for one weapon and it stays changed for the next.

What it does:

* The ring is **circumscribed**, not inscribed, so every facet sits on or outside the cylinder's surface. The overshoot is `1/cos(π/sides)`: 3.5% at 12 sides, 2.0% at 16, 0.9% at 24. Collision inside the visible weapon is collision the player never feels in VR, so erring outward is the point.
* The hull is built analytically rather than through Qhull. A cylinder's hull is two regular polygons, so there is nothing for a solver to discover, and the vertex order stays deterministic.
* `2 × sides` vertices and `sides + 2` half spaces, both written lexicographically sorted as vanilla files have them.
* Half spaces carry an outward normal and **minus** the support distance: `w = -dot(n, v_support)`. That is what Bethesda's own meshes hold — measured across five reference files, where every stored w was exactly minus the dot product of its normal with the furthest vertex, with no radius term. **ALPHA 11 wrote this with the opposite sign and was wrong**; fixed in ALPHA 12. A wrong sign there renders perfectly, since NifSkope draws the shape from its vertices and never reads the planes, and is inside out in the engine, which reads them.
* The two generators in this fork disagree about the radius term by exactly `Radius`: `spCreateCVS` writes `-support`, matching the references, while `spCylinderToConvexHull` writes `-support + Radius`. At the house value of 0.001 Havok that is 0.07 Skyrim units — a rounding error, not a defect, and recorded here only so the two are not read side by side and one taken for broken. **What matters is the sign.**
* The **material is copied from the cylinder**, never defaulted. It is a per-weapon choice.
* Every reference to the cylinder is repointed in a single pass, so a rigid body's `Shape`, a `bhkConvexTransformShape` wrapper and an entry in a `bhkListShape`'s `Sub Shapes` array are all handled without special cases. The surrounding collision hierarchy and transforms are untouched.
* It refuses rather than writing a broken shape when the cylinder has no length or no radius, or when the collision radius is too large for the shape to survive being shrunk by it.

**There is no undo.** NifSkope's undo stack covers values typed into Block Details, not spells that insert and remove blocks. Close without saving to back out. Conversion is also the last edit you can make to that shape, since the nudge keys cannot move a hull as a unit.

#### Building collision from part of a mesh

The convex hull of a whole weapon is a slab: it bridges the guard to the blade tip and swallows the grip, and every bit of that bridge is collision in empty air. No setting fixes that, because the weapon is not convex — collision for a weapon is always *several* hulls, and the only real question is which faces go in which.

Switch on **Collision Region** on the **Render toolbar** — beside Select Object and Select Vertex, not in the Render menu — paint over the part you want, then **right-click the shape → Havok → Create Convex Shape from Selection**. The mesh is never split: the selection is editor state and the only thing written is the new shape.

| action | what it does |
|---|---|
| **click** | take the faces under the brush — click painted ones to drop them |
| **drag** | paint faces freehand under the brush |
| **drag off the mesh** | orbit the camera, exactly as with the mode off |
| **Ctrl + drag** | erase them again |
| **Shift + drag** | orbit from anywhere, including over the mesh |
| **`[`** / **`]`** | brush radius, 1–48 screen pixels |
| **`B`** | grow the selection to the nearest crease |
| **Shift + `B`** | grow across the whole connected piece, creases and all |
| **`,`** / **`.`** | crease angle, 5°–175° |
| **Esc** | clear the selection |
| **the button again** | leave the mode — the selection is kept, just not drawn |

The brush radius is in *screen* pixels, so zooming in gives finer control, and the brush is drawn as the mouse cursor. All of these keys only do anything while region select is on.

Three ways to select, because no one of them suits every weapon:

* **Shift + B** spreads across shared edges with no limit and takes the whole connected piece. Where the blade was never welded to the grip — which is a lot of weapon meshes — that is the entire job in one click.
* **B** stops at folds sharper than the crease angle. That is how you get a guard, a pommel, a ricasso or langets: anything the modeller built as a distinct lump.
* **The brush** covers everything else, including the blade that merges smoothly into its handle with no edge anywhere to stop at.

A brush paints what you can see, so painting one side of a blade selects one side of a blade, and the hull of that is a flat sliver. **B** and **Shift + B** cross to the back faces, because adjacency does not care about visibility: paint roughly where, then grow to make it solid. The spell tells you plainly if the faces do not enclose a volume.

| setting | default | what it does |
|---|---|---|
| **Collision Radius** | 0.001 | the shape's Havok shell, in Havok units |
| **Grow** | 0.0 | pushes the finished hull outwards, in Havok units |
| **Precision** | 0.25 | hull simplification tolerance, as in `Create Convex Shapes` |

Remembered between runs under `Spells/Havok/Create Convex Shape from Selection`.

`Grow` exists because a hull is flat between the vertices it was built from and therefore cuts slightly inside the mesh — and collision inside the visible weapon is collision the player never feels in VR. It moves the half spaces and the vertices together, so the hull still bounds itself. It defaults to 0 because the right amount depends on the weapon; a silent nonzero default would quietly inflate every hull you build.

Other things worth knowing:

* Hulls **accumulate**. A new hull is added to the collision object's `bhkListShape`, creating one if there is not already one, so blade, guard and grip are built one at a time and end up as sub-shapes of one list. To start over instead, tick **Replace Existing Collision Shapes** in the build dialog — that checkbox is the only control over it, and upstream's "combine or replace?" question is gone, since it could only ever appear when the box had been left clear and so asked again, in the opposite direction, what the dialog had already been told.
* **What already has collision is drawn in light blue**, filled and see-through, for as long as the mode is on — whether or not Show Collision is enabled. Coverage is the question the mode exists to answer, so one colour for every shape reads better than eight Havok layer colours, and the fill shows volume where a wireframe hull over a wireframe mesh is just more lines.
* **The selection survives the hull built from it**, and the scene rebuild that writing a hull causes. Build, look, grow, build again. It is cleared only by **Esc** or **Havok → Clear Painted Selection**.
* **`Create Convex Shapes` is hidden while the mode is on.** The two entries sit together with nearly the same name and the whole-mesh one swallows the weapon in a single slab.
* The **material is copied from the shape already on the weapon**, never defaulted.
* The grow **welds vertices by position** before looking at which faces touch. A mesh duplicates vertices at every UV seam and shading split, so two triangles that visibly share an edge often share no index — growing on indices alone stops dead at an invisible seam down the middle of a blade.
* Faces hidden behind other faces cannot be painted, which is what a brush should do. Orbit with Shift + drag to reach them.

**There is no undo** for the hull, for the same reason as the cylinder conversion. The selection itself is free: Esc and paint again.

### What a build costs, and the settings that decide it

Every generation appends one timestamped line to **`acp-log.txt`, beside the executable** — input and output counts, milliseconds per stage, and the settings that produced them — and prints the same line to the Messages window. Nothing to switch on.

```
in: 85 verts 112 tris  ->  out: 1 shape(s), 27 hull verts, 36 planes
  | gather 0 ms, simplify 0 ms, CoACD 46470 ms, qhull 0 ms, shrink 0 ms, write 44 ms
  | CoACD on, radius 0, precision 0.02, max hulls 1, threshold 0.02, ...
```

**CoACD runs on a worker thread**, behind a progress dialog that names the stage it is in — those names are CoACD's own, read out of its log — counts the seconds, and offers Cancel. Cancel cannot stop the library, which exports no cancel of any kind, so it stops waiting and leaves the file untouched. CoACD's warnings now reach the Messages window too, including the one that explains why you got more hulls than you asked for.

What the settings actually do, measured by driving the CoACD library directly rather than inferred:

* **`Max Convex Hull` is a merge target, and 0 or -1 mean "do not merge"** rather than "no limit" — `merge` is set from `maxConvexHull > 0`. Give it a real number and it hits it.
* **`Max Convex Hull Vertex` is a CoACD parameter the shape writer never reads.** With CoACD off it does nothing at all. Hull density in that path is set by **Precision**, which becomes Qhull's roundoff.
* **Cost is how concave the selection is, judged against `Threshold`.** The same 50-triangle patch takes 67 ms smooth, 7.1 s with a shallow zigzag and 29.2 s with a deep one, all at threshold 0.02 — and 3.2 s at 0.10. Sample Resolution, the MCTS values, input scale, extrude and PCA are all within noise.
* **Preprocess Mode costs 23 seconds against 66 ms**, and changes the answer: it voxel-remeshes the input into a closed manifold first, so the hull comes from a reconstruction of your selection rather than your selection.
* **The same settings give the same hull.** Seed 0 is deterministic, so re-running an unsatisfying result changes nothing — change **Random Seed**.

With `Max Convex Hull` at 1, CoACD decomposes and then merges back to one piece, which is the convex hull of the input — what Qhull already returns in under a millisecond. Switch **Enable CoACD** off for single-region work.

### Reorder blocks on save

**Settings → General → NIF → Saving.** Off by default. Every save then ends with `Sanitize → Reorder Blocks`, which a collision build needs anyway: blocks a spell inserts land at the end of the file, not in the order the game expects, and on save it is the last thing to touch the file.

Upstream keeps this out of auto-sanitize because renumbering can repoint a Creation Kit alternate-texture record, which addresses a sub-object by position. The practical rule is about the order of work — assign alternate textures in the CK **after** the nif is final. The reorder preserves sibling order, so it renumbers blocks without restructuring them. A painted selection is cleared before it runs, because reordering invalidates the index the selection follows.

### Headless mode — editing NIFs with no window open

Normally NifSkope is something you click in: open a mesh, find a block, change fields, save. **Headless mode** runs the same program with `--no-gui` plus a command, so it opens the file, applies one operation, saves it and exits. Nothing appears on screen.

Upstream added headless mode in June 2026 and it is still unreleased — it exists only in `develop` builds, which is why the tagged NifSkope releases ignore `--no-gui` entirely.

**Why it matters: it turns a mesh edit into something you can type.** And anything you can type, an AI assistant can run for you. Instead of opening forty meshes and repeating the same fiddly block edit in each, you describe what you want — *"strip the ENB particle lights out of these meshes"* — and the assistant runs one command against the folder. The work that made this fork worth building is exactly that shape: hundreds of weapon meshes, the same small edit in each.

This fork adds three operations to the fourteen upstream already has:

```
--SetEffectShaderEmission <path>   zero a BSEffectShaderProperty's Base Color
                                   RGB and Base Color Scale, keeping the colour
                                   alpha and the rest of the shader data
--RemoveBranch <path>              remove a named block and its descendants,
                                   then reorder blocks before saving
--BlockName <name>                 names the target block for both of the
                                   above; exact, case-sensitive
```

```powershell
NifSkopeR.exe --no-gui --RemoveBranch "C:\meshes" --BlockName "EnbParticleLight01"
```

Upstream's own fourteen cover bounds, tangent spaces, index optimisation, duplicate and unused vertex removal, unused strings, bogus nodes, property merging, block reordering, sanitising before save, and three Starfield geometry conversions. `--help` lists them all.

**Three things to know before pointing an assistant at your meshes:**

* **Every operation overwrites the input file in place**, and a folder argument is processed **recursively**. There is no dry run and no backup. Work on copies.
* **`--BlockName` is exact and case-sensitive.** A near-miss matches nothing rather than erroring. It does say so — `Skipped (named block not found or name is ambiguous)` — but **the exit code is 0 either way**, so a script that only checks the exit code cannot tell a no-op from a successful edit. Capture stdout and look for `Saved`.
* **The exe is GUI-subsystem**, so it cannot write to the console that launched it. Run it directly and `--no-gui` appears to do nothing at all. Redirect its output to a file, or use a small wrapper script that does.

### What changed in the source

| file | change |
|---|---|
| `src/glview.cpp` | the feature: key mapping, application-level event filter, `nudgeWouldClaim`, `nudgeActive`, `nudgeApply`, `nudgeTick`, frame-loop hook; the region brush and the grow operations |
| `src/glview.h` | key enum, step constants, ramp state, `eventFilter` declaration; region brush and grow declarations |
| `src/gl/glscene.h` / `.cpp` | the `SelRegion` mode and the face selection it holds |
| `src/gl/glshape.h` / `.cpp` | `drawRegionSelection`, the overlay for the selected faces |
| `src/main.cpp` | window title: `NifSkope R` plus a build marker; and the three headless CLI operations |
| `src/spells/havok.cpp` | `Convert Cylinder to Convex Hull`, the right-click spell that bakes a positioned `bhkCylinderShape` into a `bhkConvexVerticesShape`; `Create Convex Shape from Selection`, which builds one from painted faces |
| `src/nifskope_ui.cpp` | the Collision Region action |
| `src/ui/nifskope.ui` | removed the bare `Z` shortcut from `aViewCenter`; added `aSelectRegion` |
| `NifSkope.pro` | `TARGET = NifSkopeR` |

**One upstream behaviour is removed:** bare `Z` no longer triggers View → Center Viewport. The menu item itself still works. `L` and `W` are *not* removed — Left View and camera-forward keep working, and are taken over only while a collision block they can edit is selected.

### Telling builds apart

The title bar reads `NifSkope R …` and ends with a marker naming the feature set. If that marker is absent, it is a stock build and none of this works.

### Full documentation

**[ACP-CHANGES.md](ACP-CHANGES.md)** — what each key writes and why, the rotation-axis finding, all four implementation traps (Qt focus, shortcut dispatch order, conditional key claiming, the Ctrl guard), build notes including two DLLs the build does not deploy, and the version history.

---

This is an experimental fork of 2.0.dev9 with many fixes and improvements, including:

* Rendering support for Starfield materials.
* Updates for file format changes in the current versions of Fallout 4, Fallout 76 and Starfield.
* glTF export and import for Skyrim SE, Fallout 4, Fallout 76 and Starfield. Import is limited to geometry only (no textures), and does not support Skyrim skin partitions.
* Resource (texture and material) files can be extracted, either the textures and materials used by the model, or files selected in an archive browser.
* Material and texture choosers, with texture preview.
* Support for saving screenshots with transparency in DDS or PNG format.
* Improved archive browser, all mesh archives in a game folder can be opened and browsed at once.
* Triangle selection with Shift-clicking.
* Improvements to the UV editor and lighting widget.
* Fallout 4, Fallout 76 and (with limitations) Starfield material editing.
* Shading has been implemented again for Oblivion and Fallout 3/New Vegas (it was removed in 2.0.dev7), and improved for many of the games.
* Fallout 76 and Starfield rendering can use cube maps or Radiance HDR files for image based lighting, and as background (skybox).
* Several mesh spells and OBJ import now support BSTriShape geometry, and new spells (including a mesh simplifier) have been added.
* Batch processing of multiple NIF files, with a limited selection of spells (update bounds, remove unused/duplicate vertices, etc.).
* The source code has been updated to use Qt 6 and core profile OpenGL 4, but it can still be compiled with Qt 5.15.
* DPI scaling on high resolution displays.

See [CHANGELOG.md](https://github.com/fo76utils/nifskope/blob/develop/CHANGELOG.md) for details.

### Download

Binary packages for Windows and Linux can be downloaded from [Releases](https://github.com/fo76utils/nifskope/releases). The most up to date builds are automatically generated on any change to the source code, and are available as artifacts from GitHub workflows under [Actions](https://github.com/fo76utils/nifskope/actions). Note that downloading artifacts requires signing in to GitHub. Binaries have been built for CPUs with support for AVX2, or AVX and F16C (NifSkope\_noavx2.exe).

You can also download the latest official release from [niftools/nifskope](https://github.com/niftools/nifskope/releases), or development builds from [hexabits/nifskope](https://github.com/hexabits/nifskope/releases).

**Notes:**

Running NifSkope under Wayland on Linux may require setting the QT\_QPA\_PLATFORM environment variable to "xcb":

    QT_QPA_PLATFORM=xcb ./NifSkope

The resource manager in this version of NifSkope is optimized for PCs with solid-state drives. While hard disk drives generally also work, if the number of loose resources is large, load times can be significantly shorter on an SSD when the data is not cached yet by the operating system.

#### Command-line (headless) usage

NifSkope can be run without a GUI by passing the **-no-gui** flag. In this mode the application performs batch operations and exits, without opening any window.

    NifSkope -no-gui --ConvertToInternalGeometry <path>
    NifSkope -no-gui --ConvertToExternalGeometry <path>
    NifSkope -no-gui --ConvertToExternalGeometry <path> -o <folder>
    NifSkope -no-gui --RemoveUnusedStrings <path>
    NifSkope -no-gui --RemoveDuplicateVertices <path>
    NifSkope -no-gui --RemoveUnusedVertices <path>
    NifSkope -no-gui --GenerateMeshLODs <path>
    NifSkope -no-gui --OptimizeIndices <path>
    NifSkope -no-gui --AddTangentSpacesAndUpdate <path>
    NifSkope -no-gui --UpdateBounds <path>
    NifSkope -no-gui --CombineProperties <path>
    NifSkope -no-gui --RemoveBogusNodes <path>
    NifSkope -no-gui --ReorderBlocks <path>
    NifSkope -no-gui --SanitizeBeforeSave <path>

Running with **-no-gui** and no further option prints a usage summary and exits with a non-zero code.

| Option | Argument | Description |
|--------|----------|-------------|
| `--ConvertToInternalGeometry` | `<path>` | Convert all external `.mesh` geometry in Starfield NIF file(s) to internal geometry. `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. Non-Starfield files (BSVersion < 170) and files that already use internal geometry are skipped without modification. |
| `--ConvertToExternalGeometry` | `<path>` | Convert internal geometry in Starfield NIF file(s) to external `.mesh` files. `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. Non-Starfield files (BSVersion < 170) and files that already use external geometry are skipped without modification. Uses `-o` output folder when provided; otherwise falls back to the saved output directory from GUI `Convert to External Geometry` and reports an error if neither is available. |
| `-o`, `--OutputFolder` | `<folder>` | Optional output folder used by `--ConvertToExternalGeometry` for writing exported `.mesh` files. |
| `--RemoveUnusedStrings` | `<path>` | Remove any unreferenced strings from the NIF header. `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. |
| `--RemoveDuplicateVertices` | `<path>` | Remove duplicate vertices from all geometry blocks (BSTriShape, BSGeometry, NiTriShape, etc.). `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. **Warning:** for Starfield NIFs this operation may break any associated morph files; no morph file check is performed. |
| `--RemoveUnusedVertices` | `<path>` | Remove unused vertices from all geometry blocks (BSTriShape, BSGeometry, NiTriShape, etc.). `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. **Warning:** for Starfield NIFs this operation may break any associated morph files; no morph file check is performed. |
| `--GenerateMeshLODs` | `<path>` | Generate Starfield mesh LODs for internal BSGeometry blocks. `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. Non-Starfield files (BSVersion < 170) are skipped without modification. |
| `--OptimizeIndices` | `<path>` | Optimize triangle index ordering for vertex cache efficiency across all geometry blocks (BSTriShape, BSGeometry, NiTriShape, etc.). `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. |
| `--AddTangentSpacesAndUpdate` | `<path>` | Add missing tangent space arrays and update tangent/bitangent data where applicable. `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. |
| `--UpdateBounds` | `<path>` | Update bounding spheres/boxes for contained geometry where applicable. `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. |
| `--CombineProperties` | `<path>` | Combine duplicate shader properties (NiProperty, NiSourceTexture, BSShaderTextureSet) into a single shared block. `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. |
| `--RemoveBogusNodes` | `<path>` | Remove useless or incorrect block types for the target NIF version where applicable. `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. |
| `--ReorderBlocks` | `<path>` | Reorder blocks so the game can properly load them. `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. |
| `--SanitizeBeforeSave` | `<path>` | Fix minor errors (for example duplicate block names) before save. `<path>` may be a single `.nif` file or a folder; folders are searched recursively. Files are overwritten in-place. |

#### Auto-sanitize exclusions

Use **Settings > Auto-Sanitize** to exclude block types from individual automatic
operations. Starfield camera names have built-in protection. See the
[configuration and editor guide](AUTOSANITIZE.md) for details.

#### Building from source code (Qt 6)

Compiling NifSkope requires Qt 6.4 or newer, or Qt 5.15. On Windows, [MSYS2](https://www.msys2.org/) can be used for building. After running the MSYS2 installer, use the following commands in the MSYS2-UCRT64 shell to install required packages:

    pacman -S base-devel mingw-w64-ucrt-x86_64-gcc
    pacman -S mingw-w64-ucrt-x86_64-qt6-base
    pacman -S mingw-w64-ucrt-x86_64-qt6-imageformats mingw-w64-ucrt-x86_64-qt6-tools
    pacman -S git

Using the MSYS2-CLANG64 environment instead of UCRT64 is also supported, in this case, the **ucrt** in the package names needs to be replaced with **clang**.

All installed MSYS2 packages can be updated anytime later by running the command '**pacman -Syu**'. To download the complete NifSkope source code, use '**git clone**' as follows:

    git clone --recurse-submodules https://github.com/fo76utils/nifskope.git

Finally, run '**qmake6**' and then '**make**' in MSYS2-UCRT64 to build the source code (the -j 8 option sets the number of processes to run in parallel). The resulting binaries and required DLL files and resources are placed under '**release**'.

    cd nifskope
    qmake6 NifSkope.pro
    make -j 8

By default, code is generated for Intel Haswell or compatible CPUs, including the AMD Zen series or newer. Running qmake with the **noavx2=1** option reduces the requirement to Intel Ivy Bridge or AMD FX CPUs, and **nof16c=1** to Sandy Bridge. To build for even older hardware, use **noavx=1** or edit the compiler flags in NifSkope.pro.

Adding the **debug=1** option to the qmake command enables compiling a debug build of NifSkope.

##### Building from source code (Qt 5)

Compiling with Qt 5 is needed on Windows versions older than 10. The steps are similar to above, but **qt6** is replaced with **qt5** in all package names, and **qmake-qt5** should be run instead of **qmake6**.

### Issues

Anyone can report issues specific to this fork at [GitHub](https://github.com/fo76utils/nifskope/issues).


### Contribute

You can fork the latest source from [GitHub](https://github.com/fo76utils/nifskope). See [Fork A Repo](https://help.github.com/articles/fork-a-repo) on how to send your contributions upstream. To grab all submodules, make sure to use `--recursive` like so:

```
git clone --recursive git://github.com/<YOUR_USERNAME>/nifskope.git
```

For information about development:

- Refer to our [GitHub wiki](https://github.com/niftools/nifskope/wiki#wiki-development) for information on compilation.


### Miscellaneous

Refer to these other documents in your installation folder or at the links provided:


## [GLTF IMPORT/EXPORT](https://github.com/fo76utils/nifskope/blob/develop/README_GLTF.md)

## [TROUBLESHOOTING](https://github.com/fo76utils/nifskope/blob/develop/TROUBLESHOOTING.md)

## [CHANGELOG](https://github.com/fo76utils/nifskope/blob/develop/CHANGELOG.md)

## [CONTRIBUTORS](https://github.com/fo76utils/nifskope/blob/develop/CONTRIBUTORS.md)

## [LICENSE](https://github.com/fo76utils/nifskope/blob/develop/LICENSE.md)
