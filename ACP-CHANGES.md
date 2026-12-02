# NifSkope R — collision editing for the Accurate Collision Project

A fork of [fo76utils/nifskope](https://github.com/fo76utils/nifskope), branched
from `develop` at `3797c89` (build of Nov 16 2026).

It adds six things:

1. **Havok collision shapes can be edited from the keyboard**, in small exact
   steps, without leaving NifSkope.
2. **A `bhkCylinderShape` can be baked into a convex hull** from the
   right-click menu, so a cylinder can be used as an editing guide and
   still ship as something the engine supports.
3. **A region of a mesh can be painted and turned into one hull**, so a blade,
   a guard and a grip each get their own collision without the mesh being
   split.
4. **Collision already on the weapon is visible while painting** -- drawn
   light blue and see-through, so what is covered reads at a glance.
5. **The generation reports itself** -- a timestamped line per build in
   `acp-log.txt` and the Messages window, and a progress dialog for the
   decomposition that names its stage and can be cancelled.
6. **Three headless command-line operations**, for editing meshes with no
   window open.

There is also one new setting, `Reorder blocks on save`, off by default.

Nothing else is changed. No upstream behaviour is removed except one menu
shortcut, noted below.

## Why

Upstream already has mouse-drag transforms — hold **I**/**O**/**J**/**K** and
drag. They do not work on collision. `GLView::transformItem` rejects every bhk
block before doing anything:

```cpp
if ( !nif->blockInherits( iBlock, { "BSGeometry", "BSTriShape",
                                    "NiNode", "NiTriBasedGeom" } ) ) return;
```

No `bhk` type inherits from any of those, so `bhkConvexTransformShape`,
`bhkBoxShape`, `bhkCapsuleShape`, `bhkConvexVerticesShape` and
`bhkRigidBody`/`bhkRigidBodyT` all hit that early return. No message, no error —
the drag silently does nothing. Dragging the parent `NiNode` works, but it moves
the mesh along with the collision, so it cannot be used to fit one against the
other.

The drag transforms have a second limitation worth recording, because it makes
them look broken even on a mesh: `I`/`O`/`J`/`K` reach `kbdState` only through
`GLView::keyPressEvent`, and `GLView` is a `QWindow` set to `ClickFocus`. Unless
the viewport itself holds keyboard focus the modifier never arrives, so picking a
block in the Block List and then holding `O` does nothing. In practice the
feature is used by clicking the shape in the viewport, which selects it and
focuses the viewport in one action. That route is closed for collision blocks,
which viewport picking does not select — the same reason the nudge keys here are
routed through an application-level event filter instead.

The work this fork exists for is VR weapon collision, where shapes have to be
adjusted against the mesh by small amounts, repeatedly, and judged by eye. Mouse
dragging is the wrong instrument for that even where it works. Arrow keys with a
fixed step are exact and repeatable.

## Diagnostics

Set `NIFSKOPE_ACP_LOG` to a file path and the nudge writes one line per key
event and per edit to it: the key code and modifiers as Qt reports them, which
widget had focus, whether the nudge claimed the key, and for each write the
value before, the value written and the value read back from the model. With
the variable unset -- every normal run -- nothing is opened or formatted.

```powershell
$env:NIFSKOPE_ACP_LOG = "$env:TEMP\acp-nudge.log"; & "...\NifSkopeR.exe"
```

This exists because a reported "Shift+Y will not increase, only decrease" fault
turned out to be **keyboard ghosting, not a bug**. The log showed Shift+Y+Left
arriving 42 times and editing correctly, Alt+Y+Right arriving 42 times and
editing correctly, and Shift+Y+Right producing *no event of any kind* -- not
even the `ShortcutOverride` Qt sends before any shortcut can consume a press.
A key the process never receives cannot be a fault in the process. Most
keyboards block certain three-key combinations; the other Shift key, or Up
instead of Right, usually goes through.

Reach for this before theorising about the nudge again. Reasoning about the
code ruled out every candidate it could and still had the answer backwards;
one run of the log settled it in a minute.

## Controls

Select the collision block in the **Block List** first — `scene->currentBlock`
is what the feature acts on, and clicking in the viewport picks geometry, not
collision. Then hold a modifier and tap the arrow keys. Up/Right increases,
Down/Left decreases.

| hold | effect | block | step per tap |
|---|---|---|---|
| **R** | radius | `bhkCapsuleShape`, `bhkCylinderShape` | 0.0001 |
| **L** | length, both ends | `bhkCapsuleShape`, `bhkCylinderShape` | 0.0001 per end |
| **Shift + L** | length, first end only (`First Point` / `Vertex A`) | `bhkCapsuleShape`, `bhkCylinderShape` | 0.0001 |
| **Ctrl + L** | length, second end only (`Second Point` / `Vertex B`) | `bhkCapsuleShape`, `bhkCylinderShape` | 0.0001 |
| **W / L / H** | `Dimensions` X / Y / Z (half-extents) | `bhkBoxShape` | 0.0001 per side |
| **X / Y / Z** | translate along that axis | transform shapes, capsules, rigid bodies, convex hulls (cylinders below) | 0.0001 |
| **Shift + X / Y / Z** | rotate about that axis | transform shapes, capsules, rigid bodies, convex hulls — **not** cylinders | 0.01° |
| **S** | scale about the shape's own centroid | `bhkConvexVerticesShape` | 0.0001 at the furthest vertex |

**Capsules and cylinders share R and L**, but not position editing. Both are an
axis between two end points plus a radius, so the radius and length keys work on
either; the field names differ (`First Point`/`Second Point` against
`Vertex A`/`Vertex B`), which `AxisEnds` hides.

**A cylinder's position is edited per vertex.** `Vertex A` and `Vertex B` are
`Vector4`, and all four components are addressable:

| hold | effect | field |
|---|---|---|
| **X / Y / Z / W** | both vertices | `Vertex A` and `Vertex B` |
| **Shift + X / Y / Z / W** | first vertex only | `Vertex A` |
| **Alt + X / Y / Z / W** | second vertex only | `Vertex B` |

Three things follow from that, all deliberate:

* **W is overloaded.** It is the fourth component while a cylinder is selected,
  the box width while a `bhkBoxShape` is, and camera-forward otherwise. The
  selected block decides, in `eventFilter()`, so neither branch has to test for
  the other.
* **A cylinder has no rotate key.** Shift selects a vertex here, so it cannot
  also mean rotate. The cylinder branch in `nudgeApply()` sits before the
  Shift-rotate branch and returns, so a cylinder never reaches it.
* **Alt carries Vertex B, not Ctrl.** Ctrl+X, Ctrl+Y and Ctrl+Z are Cut,
  Redo and Undo; binding them shadowed all three while a cylinder was
  selected, which was not worth it. Alt+X/Y/Z/W collide with nothing, and a
  bare Alt still reaches the menu bar because only Alt *with* one of those
  keys is swallowed. Ctrl+L is unchanged — it is genuinely free.

The W component is one Havok ignores on a cylinder. It is written anyway,
because it is a real field visible in Block Details and nothing else in the
editor steps it. Everywhere else -- X/Y/Z moves, length, rotation -- W is read
back and written again unchanged rather than zeroed.

Hold an arrow past 0.35 s and it ramps: 30 steps/s doubling every 0.6 s, capped
at 1500 steps/s.

The keys work wherever focus is — Block List, Block Details or viewport.

### Units

**The step applies to the raw field value as shown in Block Details**, not to
world units. Those fields are Havok units, 1/69.99125 of world scale, so one
0.0001 tap is about 0.007 world units and the ramp tops out near 10.5 world
units/s. Editing the displayed number directly means there is no conversion to
get wrong: what you see change is exactly what the key moved.

### What each key writes

* **R** writes `Radius`, `Radius 1` **and** `Radius 2`. A capsule stores its
  radius three times and all three must agree, or the shape renders and collides
  inconsistently.
* **L** on a capsule slides the end points along the capsule's **own** axis,
  never a world axis, which is what keeps a tilted capsule tilted. Plain L moves
  both symmetrically about the midpoint. Shift and Ctrl pin one end and move the
  other, which necessarily shifts the midpoint — that is why plain L still exists
  beside them. The moved end is written from the pinned end plus the new length,
  so the pinned end stays bit-exact and the length never accumulates float drift
  along the axis. Holding Shift and Ctrl together does nothing rather than guess
  an end.
* **W / L / H** write `Dimensions`, which are **half-extents**: one tap moves the
  displayed number by 0.0001 and so grows the box by that much on each side,
  0.0002 overall, symmetrically about its own centre. A box has no position of
  its own, so to hold one face still you must move the parent transform shape
  too. L maps to Y because that is the long axis of a Skyrim weapon; nothing in
  the format itself calls an axis "length".
* **X / Y / Z** write the translation column of `Transform` for transform
  shapes, both end points together for a capsule, or `Translation` for anything
  else carrying one.
* **Shift + X / Y / Z** rotate. The delta is built with `fromEuler()` with
  exactly one non-zero angle — which for a single axis is unambiguous — and then
  **multiplied** into the stored rotation. Decomposing the stored rotation to
  Euler, changing one angle and recomposing would drift over repeated taps and
  would break at gimbal lock; multiplication cannot. A transform shape rotates
  its three basis columns and leaves the translation alone, so the shape spins in
  place instead of orbiting. A capsule swings both end points about their
  midpoint. A rigid body goes through `fromQuat` and `toQuat`.

Every edit clamps, so a radius, half-extent or length can never reach zero or
invert.

## Converting a cylinder to a convex hull

`bhkCylinderShape` is easy to place by hand — two end points and a radius,
every one of them nudgeable — but Bethesda's games do not use it, so a
cylinder is a good editing guide and a bad thing to ship. **Convert Cylinder to
Convex Hull**, on the Havok page of the right-click menu, bakes the cylinder
that was positioned on screen into a `bhkConvexVerticesShape` and deletes it.

It is registered as an ordinary spell, so it appears in the context menu of
both the Block List and the viewport with no extra wiring, and
`isApplicable` returns true only for an exact `bhkCylinderShape`.

Two settings are remembered under `Spells/Havok/Convert Cylinder to Convex
Hull`: `Sides` (default 16, range 6–64) and `Radius` (default 0.001, the ACP
house value for hulls — NifSkope's own default of 0.05 is 3.5 Skyrim units,
larger than many whole weapons). They are global, not per file.

### Decisions worth recording

**Analytic, not Qhull.** `spCreateCVS` routes mesh vertices through
`compute_convex_hull()`. A cylinder needs none of that: its hull is two regular
polygons. Generating it directly keeps the vertex order deterministic and
avoids Qhull's roundoff behaviour at coarse precisions, which has produced bad
hulls in this project before.

**Circumscribed, not inscribed.** The ring radius is
`Cylinder Radius / cos(π/sides)`, so each face is tangent to the cylinder at its
midpoint and the corners sit outside it. An inscribed ring would put every
facet *inside* the shape that was positioned on screen, and in VR collision
inside the visible weapon is collision the player never feels.

**Nothing is scaled.** `Vertex A`, `Vertex B` and `Cylinder Radius` are already
in Havok units, and so are a `bhkConvexVerticesShape`'s vertices. There is no
conversion, and therefore no conversion to get wrong.

**The W component of `Vertex A` / `Vertex B` is dropped.** `drawCylinder` reads
only the first three components, so W is not part of the shape being
positioned. It is editable with the W key because the field is there, not
because it means anything here.

**Half-space convention.** Outward normal, and *minus* the support distance,
with the shell radius added back because the planes are pulled inward by it:

```
w = -dot( n, v ) + Radius
```

**ALPHA 11 shipped this with the sign the other way round, and it was wrong.**
Corrected in ALPHA 12. The reasoning that produced the error is worth keeping,
because it was not careless:

* `nif.xml` documents the fourth component as "minus the dot product of v and
  n" — which is correct.
* Two generators appeared to contradict it and to agree with each other:
  `spCreateCVS` ends at `norms[i][3] * -1 - radius`, and
  `nifcoll_core._planes_from_mesh` in the ACP toolkit writes `p[3] - r` over a
  positive `w = dot(n, v)`. Two implementations against one comment looked
  decisive.
* It is not. `spCreateCVS` flips **twice** — `hullPlanes.append( Vector4( n,
  -hullNorms[i][3] ) )` first turns Qhull's offset into a positive support
  distance, and the later `* -1` turns it back. Its stored w is negative, as
  the XML says. Only the toolkit disagrees, and the toolkit is ours.
* Checked against Bethesda's own meshes in the end, which is what should have
  happened first: three Creation Club meshes, 112 planes between them, and
  every stored w was exactly minus the dot product of its normal with the
  furthest vertex, to five decimals, in Havok units. The format is not
  ambiguous and never was.

A wrong sign here renders perfectly, because NifSkope draws the shape from its
vertices and never reads the planes. The engine does read them. **Two
implementations agreeing with each other is not evidence about a file format —
the files are.**

The same error is still in `nifcoll_core._planes_from_mesh`, which means every
hull the ACP toolkit has written carries inverted planes. That is a separate
decision from this fork and is flagged in the project's own notes.

**The inward shift is guarded.** Havok inflates a convex shape by its radius,
so the half spaces are pulled in by that much; pulled in further than the shape
is thick, it collapses or inverts with nothing on screen to say so. The spell
refuses if the radius is within 90% of `min(Cylinder Radius, length/2)`. The
toolkit raises on the same condition for the same reason.

**Relinking is one pass, not four cases.** Rather than testing for a rigid
body, a transform wrapper and a `bhkListShape` sub-shape entry separately, the
spell builds a one-entry map and calls `NifModel::mapLinks`, which rewrites
every link in the file that pointed at the cylinder. `removeNiBlock` then runs
`adjustLinks( root, blocknum, -1 )`, which shifts every higher block number
down. Nothing references the cylinder by then, so no link is orphaned, and a
cylinder referenced from two places is handled for free.

**The material is the cylinder's own.** Copied as a `NifValue` rather than read
as a `uint`, and never defaulted. Havok materials are a per-weapon choice; a
default here is how a dagger material ends up on an axe.

### There is no undo

NifSkope's undo stack only carries `ChangeValueCommand` and friends — values
typed into Block Details through the delegate. Spells that insert and remove
blocks never reach it. **Ctrl+Z will not undo this conversion.** Closing the
file without saving is the way back.

~~Conversion is also the last edit that can be made to that shape: once it is a
set of loose vertices, the nudge keys cannot move it as a unit.~~ **No longer
true as of ALPHA 14**, which gave hulls their own nudge branch — X/Y/Z to move,
Shift+X/Y/Z to turn, S to scale, all about the hull's own centroid. Conversion
is a one-way door no more. See *Moving a hull as a unit*, below.

### Status

Shipped as ALPHA 11 and **tested in the GUI by the repository owner on
2026-11-28**: the menu entry appears for a cylinder, the settings take effect,
the hull replaces the cylinder in place, and the cylinder is gone afterwards.

The geometry was checked numerically before that build, since the two ways it
can go wrong both render correctly on screen. Across nine cases — axis-aligned
on each of X, Y and Z, tilted and off origin, a near-degenerate frame, a thin
ACP-style haft, 6 sides, 64 sides and radius 0 — every stored half space bounds
its own vertices, and no point of the cylinder's surface or either cap falls
outside the hull, both to within 4.5e-16.

Worth knowing when choosing `Sides`: a circumscribed ring overshoots the true
radius by `1/cos(pi/N) - 1`, which is 15.5% at the 6-side minimum, 3.5% at 12,
2.0% at 16, 0.9% at 24 and 0.1% at 64. Low side counts are a blunt instrument.

## Building collision from part of a mesh

The convex hull of a whole weapon is a slab. It bridges the guard to the blade
tip and swallows the grip, and every bit of that bridge is collision in empty
air. No setting fixes it, because the weapon genuinely is not convex — so
collision for a weapon is always *several* hulls, and the only real question is
which vertices go in which hull.

Up to now that question was answered numerically, outside NifSkope: spans along
a solved haft axis, typed in. That works exactly as far as a weapon is a stack
of cylinders on one axis. A curved blade, an asymmetric axe head, a crossguard
with swept quillons — the numbers stop describing it, and what the eye can see
directly has to be estimated instead.

The **Collision Region** button on the **Render toolbar** turns the eye back
on. (The toolbar, not the Render menu — that is where Select Object and
Select Vertex live, and this sits beside them.) Paint over part of
the mesh, grow the selection to the natural boundary, then right-click the
shape and choose **Havok → Create Convex Shape from Selection**. One hull, from
those faces only. The mesh is not split, not reordered, not touched at all.

### Selecting

| action | what it does |
|---|---|
| **click** | take the faces under the brush — click painted ones to drop them |
| **drag** | paint faces freehand under the brush |
| **drag off the mesh** | orbit the camera, as it does with the mode off |
| **Ctrl + drag** | erase them again |
| **Shift + drag** | orbit the camera from anywhere, including over the mesh |
| **`[`** / **`]`** | brush radius, 1 to 48 screen pixels |
| **`B`** | grow the selection to the nearest crease |
| **Shift + `B`** | grow it across the whole connected piece, creases and all |
| **`,`** / **`.`** | crease angle, 5° to 175°, in 5° steps |
| **Esc** | clear the selection |

The brush is radius in *screen pixels*, so zooming in gives finer control for
free, and it is drawn as the mouse cursor — which is the only readout there is,
since the viewport has no text layer to print one in.

Three selection methods, because no one of them covers every weapon:

* **Grow to island** (Shift+B) spreads across shared edges with no limit. On a
  mesh where the blade was never welded to the grip this is the whole job in
  one click, and a surprising number of weapon meshes are built that way.
* **Grow to crease** (B) stops where the fold between two faces is sharper than
  the crease angle. That is a guard, a pommel, a ricasso, langets — anything the
  modeller built as a distinct lump.
* **The brush** is for everything else, and for cleanup. It is also the answer
  when a blade merges smoothly into its handle with no edge anywhere to stop at.

### Decisions worth recording

**The selection lives in the Scene, not on the Shape.** Shape objects are
rebuilt whenever the model changes, so a selection held on one would vanish the
moment anything was nudged. The shape is identified by a `QPersistentModelIndex`
rather than a block number, so inserting a block cannot quietly point the
selection at a different shape.

**One render per brush sample, several discs read out of it.** Picking already
rasterises the whole viewport into an offscreen image with IDs as colours, and
reads the one pixel under the cursor. A brush is that same image with more
pixels read — a disc around the cursor, collecting the unique face IDs in it.
So there is no ray casting and no unprojecting anywhere in this feature, and
occlusion is handled for free: a face hidden behind another cannot be painted,
which is what a brush should do. `indexAt` was split into
`renderSelectionImage` + `decodeSelectionPixel` + the decode, so both the single
pick and the brush go through one render path rather than two copies of the GL
setup.

A fast drag is sampled along its whole length from **one** snapshot of that
image. Sampling only the end points would leave gaps; re-rendering per sample
would make the brush crawl. The camera cannot move mid-stroke, so one snapshot
is good for the whole segment.

**The ID image is rendered with meshes only.** `indexAt` includes collision,
nodes and furniture markers when those are shown. For the brush that would let
the collision shape already on the weapon occlude the mesh being painted —
which is the mesh you are trying to pick.

**Faces touch by position, not by vertex index.** A mesh duplicates vertices
wherever a UV seam or a shading split runs, so two triangles that visibly share
an edge frequently share no index at all. Growing on indices alone stops dead
at an invisible seam down the middle of a blade, so the grow welds vertices by
position first. Welding is exact rather than tolerance-based: duplicates at a
seam hold bit-identical positions, and a tolerance would be one more knob to
get wrong.

**`SelRegion` is set together with `SelObject`.** Region select is a third
entry in the same exclusive action group as Select Object and Select Vertex, but
its mode value keeps the `SelObject` bit, so block picking and everything else
that tests `isSelModeObject()` carries on working. You still need to right-click
the shape to build the hull.

**Left-drag paints over the mesh, and moves the camera off it.** A press that
lands on empty space, or on a mesh other than the one the selection belongs to,
does what it does with the mode switched off: it orbits. The mode costs you the
left button only while the pointer is actually over the shape you are painting.
Shift+left-drag orbits from anywhere, including over the mesh, and is taken
from the light rotation for the duration — painting the far side of a blade
means turning the model around, and there has to be a way to do it without
first aiming at the background.

**Painting one side gives a sliver, by design.** A brush paints what you can
see, so a hull built from one side of a blade is a flat sheet. The fix is the
grow keys: adjacency does not care about visibility, so B or Shift+B crosses to
the back faces. Paint says roughly where; grow makes it solid. The spell says
so outright when the selection does not enclose a volume.

**The hull is built by `Create Convex Shapes` itself, not by a second
generator.** The spell hands `Create Convex Shapes` the painted faces as a
filter and runs it — its dialog, its Qhull roundoff setting, its CoACD
decomposition, its vertex merging, its attach logic. So "from selection"
differs from the normal path in the faces it is given and in nothing else, and
there is no second implementation to keep in step. ALPHA 12 had its own smaller
dialog and its own hull code; both are gone.

The filter is read where the geometry is read, in `getShapeData`, so the
vertices still arrive with the node transform applied and the Havok scale
divided out, and only the vertices the painted faces actually use are emitted
— the hull solver is handed the vertex list itself, so an unused vertex left in
it would quietly enlarge the hull. Until ALPHA 12.3 the spell instead narrowed
the live `Shape`'s own triangle list for the duration and put it back
afterwards; see below for why that could not work.

The paragraph below described a `Grow` setting that belonged to that second
generator and no longer exists. The enclosure problem it addressed is real, and
`Create Convex Shapes` has its own answer in the Collision Radius and CoACD's
Extrude Margin:

**Grow, in the build dialog, defaults to 0.** A hull is flat between the
vertices it was built from, so it cuts slightly inside the mesh — the same
problem the circumscribed cylinder ring solves, and it matters more here, since
collision inside the visible weapon is collision the player never feels in VR.
`Grow` pushes every plane out by a fixed amount and carries the vertices with it
along the average of the planes they sit on, so planes and vertices move
together and the hull still bounds itself. The default is 0 because the right
amount depends on the weapon and is judged against the reference builds; a
silent nonzero default would quietly inflate every hull.

**The material is copied from the shape already on the weapon**, never
defaulted, and hulls accumulate: if the collision object already has a
`bhkListShape` the new hull is added to it, so regions are built one at a time.
That prompt is upstream's own behaviour, reproduced here rather than shared,
because `spCreateCVS` is long and relied on and refactoring its write path for
this would risk it for no gain.

### Reorder blocks on save (ALPHA 13.1)

**Settings -> General -> NIF -> Saving -> Reorder blocks on save.** Off by
default. With it on, every save ends with `Sanitize -> Reorder Blocks`,
which is what a collision build needs anyway: blocks a spell inserts land
at the end of the file, and that is not the order the game expects. Doing
it on save also makes it the last thing to touch the file, which is where
block ordering has to be.

Upstream deliberately keeps this out of auto-sanitize --
`spSanitizeBlockOrder::sanity()` returns false with the comment *"Can
really only cause issues with rendering and textureset overrides via the
CK"* -- so it is opt-in here rather than automatic, and the reason is
written beside the checkbox.

What that reason amounts to: a Creation Kit alternate-texture record
addresses a sub-object by position, so renumbering can repoint it. In
practice the risk is narrower than it sounds. The reorder walks the tree
depth first and preserves sibling order, so it renumbers blocks without
restructuring them -- measured across the project's 115 delivered weapons,
every one has the same sequence of geometry blocks as its source. The
rule that follows is about ordering of work, not about avoiding the
feature: assign alternate textures in the CK **after** the nif is final.

Two further consequences, both handled:

* `reorderBlocks` takes every block row out and puts it back, which
  invalidates the persistent index a painted selection uses to follow a
  renumbering. The selection is cleared before the reorder runs rather
  than left pointing at whatever now holds its number.
* The spell is all-or-nothing: it builds the complete ordering, checks
  every block is accounted for, and only then reorders. A file with a
  block unreachable from any root link fails that check, logs it, and is
  saved unchanged -- there is no half-ordered nif.

### CoACD runs on its own thread, and says where it is (ALPHA 13.0)

A decomposition takes tens of seconds -- 46 of them in the reading that
prompted this -- and until now the window simply froze for all of it, with
no elapsed time, no stage and no way out. It runs on a worker thread now,
behind a modal progress dialog that names the stage it is in, counts the
seconds, and offers Cancel. Cancel leaves the file untouched.

**Cancel cannot actually stop CoACD.** The library exports exactly three
functions -- `CoACD_run`, `CoACD_setLogLevel`, `CoACD_freeMeshArray` --
with no cancel token and no callback, and killing a thread mid-call is not
safe. So Cancel stops *waiting*: the job is abandoned, its thread runs to
its own end on a shared state that outlives the spell, and the result is
discarded. The dialog says so rather than implying an abort it cannot
perform.

**The stage names are real, not a guess.** CoACD narrates itself at log
level `info`: `- Preprocess` when preprocessing is on, `- Decomposition
(MCTS)`, `- Merge Convex Hulls`, `- Simplify Convex Hulls`, a percentage
within each, and the size of the queue of parts still to decompose. That
log was being thrown away -- the wrapper set the level to `error`.

Reading it took some finding. The library logs through spdlog's wincolor
sink, which caches the console HANDLE when the sink is constructed:
redirecting the CRT's stdout does nothing to it, and measured, breaks it
outright. So the standard output HANDLE is replaced with a pipe **before
the library is first loaded**, and left that way for the life of the
process. A drained pipe is not optional -- a full one blocks its writer,
and the writer is CoACD.

**It also recovers CoACD's warnings**, which went the same way as the
rest of the log. The one that matters here is

```
No more convex hulls to merge, cannot reach the given convex hull limits
```

which is CoACD saying, in its own words, why there are more hulls than
Max Convex Hull asked for. Warnings now reach the Messages window and
`acp-log.txt`.

One measurement worth recording from the capture: of a 14.7 second run,
`- Merge Convex Hulls` accounted for 11.4 seconds and the MCTS
decomposition for 3.3. Merging, which only happens because Max Convex
Hull is positive, is the expensive stage.

### The log writes itself now (ALPHA 12.9)

`acp-log.txt`, beside the executable, one timestamped line per convex
shape generation, no setting to turn on. `NIFSKOPE_ACP_LOG` still
overrides the path, and still switches on the chatty per-key and per-edit
events, which would bury the one line per build that is worth keeping.

The stage timings were opt-in behind that variable from the start, and
the file was empty both times it was wanted, because nobody launches a GUI
with an environment variable set. The numbers existed only in the Messages
window, to be read back by hand or photographed, and reading a timing line
off a photograph is how a wrong cause got diagnosed twice. A diagnostic
that has to be armed in advance is missing exactly when something has just
gone wrong.

The file is opened and closed per line, so it is complete on disk the
moment the line is written: a crash a minute later still leaves everything
up to it, and nothing has to be saved first.

### What the 24 seconds actually was (ALPHA 12.8)

The first timing line off a real build read `CoACD 23912 ms` for a hull of
31 vertices and 43 triangles, and the explanation offered for it -- that
Sample Resolution and the MCTS search dominate -- was wrong. The CoACD
library ships as a DLL with a plain C entry point, so it can be driven
from a few lines of ctypes without NifSkope in the way. Measured, on a
36 vertex / 50 triangle open patch, with every other setting as the log
line reported them:

| Preprocess | Resolution | Time | Hull |
| --- | --- | --- | --- |
| Off | 50 | 68 ms | 14 vertices |
| Off | 200 | 66 ms | 14 vertices |
| Auto | 50 | 2747 ms | 40 vertices |
| Auto | 200 | **23330 ms** | 40 vertices |
| On | 200 | 23371 ms | 40 vertices |

Sample Resolution is irrelevant: 96 ms at 200, 114 ms at 4000. Mesh size
is irrelevant: 18 triangles cost 18.5 seconds and 450 triangles cost 22.9,
because the voxel grid is sized by the resolution and not by the mesh.

**That is not what the 23912 ms was, though.** 23330 against 23912 looked
like a match, and it was a coincidence: preprocessing is always off on the
machine that produced the log. The second measurement, with preprocessing
off throughout, found the real driver -- how concave the patch is, judged
against **Threshold**:

| Patch | Threshold 0.02 | 0.05 | 0.10 |
| --- | --- | --- | --- |
| smooth strip | 67 ms | 4 ms | 3 ms |
| shallow zigzag | 7056 ms | 801 ms | 6 ms |
| deep zigzag | **29191 ms** | 6683 ms | 3230 ms |

CoACD recurses until every part's concavity falls below Threshold, running
its MCTS cut search at every level. 0.02 is the aggressive end of that,
and a blade face with a bevel, a fuller or a serrated edge does not reach
it easily, so the search runs over and over. 23912 ms sits between the
shallow and deep rows, which is where a real painted weapon face belongs.

The hull gets worse as well as slower. Where the search recurses hard, the
merged result comes back decimated to exactly the Max Convex Hull Vertex
cap -- 40 vertices in every slow row above -- while the same patch at a
threshold it can satisfy returns 14 to 30 vertices that came from the
patch itself. A hull pinned to the cap is a sign the decomposition fought
the geometry, not a hull anyone chose.

Both readings carry the same practical answer: with Max Convex Hull set to
1, CoACD spends all of this arriving at the convex hull of the painted
faces, which Qhull returns in under a millisecond with no decimation at
all. The log line said `qhull 0 ms` next to `CoACD 23912 ms` from the
first reading onwards.

It also changes the answer, which matters more than the time. With
preprocessing off the hull has 14 vertices; with it on, 40 -- exactly the
Max Convex Hull Vertex cap. Preprocessing voxel-remeshes the input into a
closed manifold before decomposing it, so what comes back is the hull of a
voxelized reconstruction of the painted patch rather than the hull of the
patch. A painted region is an open surface, which is precisely the input
that reconstruction has to invent geometry for.

The log line now carries Preprocess Mode and Preprocess Resolution. Their
absence is the reason one reading of it produced a confident wrong answer:
the line named everything except the two fields that mattered.

### Why the selection kept clearing anyway (ALPHA 12.7)

Two attempts at making a painted selection outlive the hull built from it
both failed, and both failed for a reason neither of them was about. The
validator added in ALPHA 12.4 drops the selection when the shape's
triangle count no longer matches the count recorded while painting. It is
called at the end of `Scene::make` -- and a shape rebuilt by `make` has no
geometry yet. `Shape::transform()` is what calls `updateData()`, and
`paintGL` calls `scene->transform(...)` *after* `scene->make(...)`, so at
the moment of validation every freshly rebuilt shape has zero triangles.
Zero is not the painted count, so the selection was thrown away on every
rebuild, which is to say after every build.

An empty triangle list now means "not loaded yet", not "changed": the
selection is dropped only when the shape has geometry and that geometry
has a different triangle count. It is the same rule as the one about a
shape being absent from the scene -- a selection is only ever discarded on
evidence, and an object that has not loaded yet is not evidence.

`Create Convex Shapes` is also hidden from the Havok menu while region
select is on. The two entries sit next to each other with nearly the same
name, and picking the whole-mesh one swallows the weapon in a single slab
and loses the selection. `Create Convex Shape from Selection` calls that
spell directly rather than through the menu, so hiding it costs nothing.

### Existing collision shows through, in blue (ALPHA 12.6)

While region select is on, every collision shape on the weapon is drawn in
one light blue instead of its Havok layer colour, and convex hulls are
filled translucently as well as outlined. The layer colour is not the
question being asked in that mode -- what is already covered is -- and one
colour reads as coverage at a glance where eight do not. The fill is what
makes it legible: a wireframe hull over a wireframe mesh is two sets of
lines and no sense of volume, while a see-through surface says which parts
of the weapon are inside collision already and still lets the mesh show
through. Depth writes are off for the fill, so it shades what is behind it
without hiding the painted faces drawn afterwards.

Collision is drawn in this mode whether or not **Show Collision** is
switched on. Having to remember a second toggle to see the answer the mode
exists to give is a trap.

The solid draw is not new code so much as revived code: upstream has it,
written against the `Options` class that no longer exists, sitting under
`#if 0` in `drawHvkShape`.

### What the CoACD settings actually bind (ALPHA 12.6)

Asked to check whether the fork had broken `Max Convex Hull` or `Max Convex
Hull Vertex`, since neither was being respected. It has not, and the
difference between what the labels promise and what the code does is worth
writing down.

`src/lib/coacd.cpp`, `src/lib/coacd.h`, `src/lib/qhull.cpp` and
`src/lib/qhull.h` are byte for byte upstream's at the fork point
(`3797c893`). In `havok.cpp` the only lines this fork removes from
upstream's generator are the `!scene && scene->renderer` null dereference
(twice), the `getShapeData` signature, the uninitialised `int i_merge,
j_merge`, and the list shape question. Nothing touches how many hulls come
back or how many vertices they have.

**`Max Convex Hull Vertex` is a CoACD parameter and nothing else.** It
appears in exactly two places outside the dialog: assigned to the `CoACD`
object when `Enable CoACD` is ticked, and forwarded to the `lib_coacd`
library. The code that writes the `bhkConvexVerticesShape` never reads it.
With CoACD switched off it does nothing whatsoever -- which is exactly the
case of a standard generation exceeding it.

**The fork's own hull is controlled by `Precision`, through Qhull's
roundoff.** `compute_convex_hull` builds the flag string `qhull i Qt E<n>`,
where `E` is Qhull's maximum roundoff and `n` is the Precision field
divided by the Havok scale. A finer precision keeps more facets, so it
keeps more vertices. There is no vertex cap in that path at all.

**`Max Convex Hull` is a merge target, not a cap**, and it is bounded by
`Threshold`: `coacd.merge` is set to `maxConvexHull > 0`, and CoACD merges
pieces only while the result stays under the concavity threshold. Asking
for one hull with a threshold of 0.02 asks for something CoACD will refuse
when merging would exceed it, and it returns what it has. `Threshold` is
the knob that moves the count; `Max Convex Hull` only says where to stop
once merging is allowed.

### One question, not two (ALPHA 12.5)

Upstream asks, after building a hull onto a weapon that already has
collision, whether to combine into a list shape or replace what is there.
That question can only ever appear with **Replace Existing Collision
Shapes** unchecked -- ticking it removes the old shape before the question
is reached, leaving nothing to ask about -- so it was asking again, in the
opposite direction, something the dialog had already been told, and its
`No` contradicted the box the user had just deliberately left clear. The
checkbox decides on its own now: clear keeps what is there and adds to it,
ticked replaces it. The question is gone.

### The selection survives the build (ALPHA 12.4)

Building a hull used to clear the faces it was built from. It no longer
does: a region is usually worth a second look -- grow it, add the back
faces, build again -- and the hull that was just made is easy to mistake on
screen for the selection it came from. It is cleared only on request, by
`Clear Painted Selection` or Esc.

Keeping it took more than deleting the call that cleared it. The build
rewrites the nif, which rebuilds the scene, and `Scene::clear` was throwing
the selection away on the way through -- so a selection could never outlive
the build made from it. The selection holds no pointer into the scene (a
persistent model index and a set of triangle numbers), so it is kept across
the rebuild and revalidated against the new scene at the end of
`Scene::make`: the shape has to still be there and still have the triangle
count it had when the faces were painted, or the selection is dropped.
`Scene::update` uses the same check, so there is one rule about when
painted faces stop meaning what they meant, in one place.

### Two crashes in the generator (ALPHA 12.3)

Generating a hull from a painted selection crashed NifSkope. Windows Error
Reporting put the fault in `Qt6Core.dll` at `QObjectPrivate::deleteChildren`,
minutes after the generation and nowhere near it, which is the signature of a
corrupted heap rather than of a bad pointer at the point of the crash. There
were two causes, both of them writes past the end of memory that was no longer
ours, and both are now fixed.

**The narrowed shape was put back into freed memory.** `Create Convex Shape
from Selection` held a `Shape *`, swapped its triangle list for the painted
faces, ran the generator and put the list back. That pointer is not safe to
hold across the generator. The generator writes to the nif, which emits
`linksChanged`, which sets `GLView::doCompile`; and it opens dialogs — the
settings dialog always, and upstream's "combine into a list shape?" question
whenever the weapon already has collision. Those dialogs run their own event
loop, a repaint gets through it, and the repaint is what acts on `doCompile`:
`paintGL` calls `Scene::make`, which calls `Scene::clear`, which deletes every
`Shape` in the scene. The two assignments that put the triangle list back then
wrote two `QVector`s into a freed object. It survived the first test because
that weapon had no collision yet, so the question never appeared and no event
loop ran at the wrong moment. The fix is the face filter described above:
nothing holds a `Shape *` across the generator any more, and the pointer is set
to `nullptr` at the point where it stops being valid so that the compiler
catches any reuse.

**A degenerate plane triple produced a NaN hull vertex, and the vertex merge
then indexed the list with an uninitialised index.** This one is upstream's,
found by reading a `-Wmaybe-uninitialized` warning that the fork's build had
been printing all along. The shrink step intersects every triple of hull planes
and keeps the points that lie inside the rest. It guards the triple with a
determinant test, but the three divisions that follow each have their own
denominator, and when every plane of a triple is nearly parallel to the x axis
— which a flat painted region makes commonplace — `x` comes out as infinity or
NaN. Nothing downstream caught it: the inside test is `h > 0.000001`, which is
false for NaN, so a NaN point was accepted as a hull vertex. The merge loop
that follows searches for the closest pair of vertices with `d < d_merge` from
a starting `d_merge` of infinity — also false for every NaN — so it found no
pair at all and left `i_merge` and `j_merge` uninitialised, then wrote
`hullVertsShrunk[i_merge]`, a `QList` subscript with no bounds check. The point
is now rejected unless all three coordinates are finite, and the merge indices
start at -1 with the loop breaking rather than indexing when the search finds
nothing.

Painting makes both of these far more likely than the ordinary path does: a
painted patch is a small, flat, often single-sided piece of mesh, which is
exactly the input that degenerates.

### A click takes what the brush covers (ALPHA 12.2)

A click takes exactly the faces under the brush and nothing else, and a click
on painted ground erases instead. ALPHA 12.1 flood-filled to the creases around
the face instead, which read as the tool deciding for you: faces beside the one
being aimed at light up too, and taking them back is work. The flood is still
there on **B**, where it is asked for rather than assumed.

**The mesh shows its edges while the mode is on**, every mesh, whether or not
anything is painted yet. A weapon with no wireframe is a flat silhouette with
nothing to aim at; with it, the collar, the flange and the langet are visible
as what they are, and you can see what you are about to pick.

The brush also stopped grabbing faces around the one being aimed at. Pixels are
counted per face first and the faces taken afterwards, so a face that catches
only the very edge of the brush — a sliver one or two pixels wide, which at a
glancing angle can belong to a section nowhere near the cursor — is left out. A
brush of radius 4 or more needs two pixels of a face before it takes it; below
that, one, since a brush that small is aiming at a single face anyway.

**Clear Painted Selection** sits next to the build spell on the Havok page of
the right-click menu, because the menu you reach for to build the hull is the
obvious place to look for the way to start again. Esc still does it from the
viewport.

### Switching the mode off keeps the selection (ALPHA 12.1)

Region select is a **toggle**, not a fourth exclusive mode. Click the button
again and the mode ends, the painted faces stop being drawn, and the selection
is still there — click it once more and the highlight comes back exactly as it
was. Picking Select Object or Select Vertex does the same.

It had to leave the exclusive action group for that: an exclusive action cannot
be unchecked by clicking it, so the only way out was to pick a different mode,
and ALPHA 12 then threw the selection away on the way out. It rides on object
mode instead — turning it on checks Select Object too, so block picking and
everything else that tests `isSelModeObject()` keeps working.

Nothing can be built from a selection you cannot see: the spell requires the
mode to be on, so a hidden selection is inert until you bring it back.

### Middle-button pan (ALPHA 12.1)

Also fixed here, and not strictly a region-select bug: the camera branches are
an if/else chain that tested the **left** button first, so a left bit left set
by a release that never arrived — which is what happens when a context menu
opens over the viewport, and right-clicking to reach the Havok menu is exactly
that — took middle-button panning away entirely, with nothing on screen to say
why. The middle button is now tested first, since holding the wheel means pan
and nothing else, and a paint stroke whose release was lost now ends at the
next mouse move and clears the stale bit with it.

### There is no undo

Same as the cylinder conversion: the spell inserts blocks, and NifSkope's undo
stack only carries values typed into Block Details. Ctrl+Z will not take a hull
back. The selection itself is free to redo — Esc and paint again.

## Moving a hull as a unit (ALPHA 14)

`bhkConvexVerticesShape` has no transform of its own — it is a bag of vertices
beside a bag of half spaces — so until now **converting a cylinder to a hull
was the last edit that shape could ever receive.** A hull one unit out of
place had to be rebuilt from scratch.

Select it in the Block List and:

| hold | effect |
|---|---|
| **X / Y / Z** | move every vertex along that axis |
| **Shift + X / Y / Z** | turn the hull about its own centroid |
| **S** | scale it about its own centroid |

Centroid, not origin, so the hull turns and grows in place instead of orbiting
the shape space's origin. The scale step is sized so the vertex furthest from
the centroid moves one `NUDGE_STEP` per tap, which keeps the key's feel the
same as every other nudge rather than making it depend on how big the hull is.

**S is camera-back the rest of the time.** Which it means is decided in
`eventFilter()` from the selected block — the same trade `W` already makes
between a box width, a cylinder's fourth component and camera-forward. The
camera key is lost only while a hull is the current block.

### Every plane keeps its own offset

This is the part that matters. A half space stores a normal and a `w`, and `w`
is tied to the vertex that normal supports. Move the vertices and every `w` is
wrong.

The obvious fix — recompute `w = -dot(n, v_support)` from the moved vertices —
would also **silently rewrite the file's convention**, and this fork has three
of them in play at once: `spCreateCVS` writes `-support` with no radius term,
`spCylinderToConvexHull` writes `-support + Radius`, and anything built before
2026-11-29 carries the inverted sign. Moving a shape is not the moment to
change any of that.

So each plane's own offset from its support vertex is measured **before**
anything moves, and written back after:

```
delta[i] = w[i] + support(n[i], verts)        // before
...                                           // move the vertices
w[i]     = delta[i] - support(n[i], verts)    // after
```

For a translation by **t**, support becomes `support + dot(n, t)`, so this
gives `w - dot(n, t)` — exactly right. For a rotation about the centroid it is
exact too, since `dot(Rn, c + R(v - c))` expands to `dot(Rn, c) + dot(n, v - c)`
and the normals turn with the vertices. Scaling is not rigid, and there the
offset is deliberately held constant while the geometry around it grows: the
offset encodes a fixed distance (a radius term, a deliberate outward grow), not
something that should scale with the shape.

A rotation is orthonormal, so the normals stay unit length and only need
turning, never renormalising.

**The arrays are left in the order they were found.** Vanilla files keep both
sorted lexicographically, and `spCylinderToConvexHull` sorts what it writes,
but neither array is indexed by anything else — and re-sorting on every tap
would make the rows jump about in Block Details while you are watching the
number you are editing.

### Status of the ALPHA 14 geometry

**Checked numerically, not in the GUI.** Both ways a plane update can go wrong
render perfectly on screen, which is how the inverted sign survived for weeks,
so the arithmetic was measured before the build was handed over.

The same update was reimplemented against a real deployed file --
`1stpersonnordicgreatsword.nif`, 9 convex shapes, 21 to 60 planes each -- and
put through six moves: translate on two axes, rotate 15 degrees and 90 degrees,
and scale both up and down.

| what was measured | result |
|---|---|
| every plane's residual before any move | exactly **+0.001** on 8 of 9 shapes, the file's own `bhkRadius`, which confirms this file's convention is `w = -support + Radius` |
| drift in that residual set after each of the six moves | **1.4e-17 to 5.6e-17** -- float noise, i.e. the relationship is carried over intact |
| planes still bounding their own vertices | yes, on every shape after every move |
| `w` after a mirror, on each of X, Y and Z | **bit-identical**, drift exactly 0.0, as the reflection argument says it must be |

The ninth shape reads +0.001575 rather than +0.001 before anything is touched
-- one plane of its own sits a little further out than its support vertex --
and that offset is carried through unchanged too, which is the whole point of
preserving the offset rather than recomputing it.

**None of this tests the Qt plumbing**: that the key is claimed, that the menu
entry appears, that the right block is edited. Those need the GUI.

## Mirroring and duplicating a hull (ALPHA 14)

Right-click a `bhkConvexVerticesShape`, on the Havok page:

* **Mirror Hull Across X / Y / Z** — adds the reflection beside the original,
  which stays where it is.
* **Duplicate Hull** — an unmirrored copy, in the same place.

Mirror makes a *copy* rather than reflecting in place, because the case it
exists for is a symmetric pair: a crossguard, two quillons, the wings of an axe
head. Build one side well, mirror it, and the second side is both free and
*exactly* symmetric, which hand-building it never is. That is where this
project's remaining error lives — all five worst figures on the Nordic
greatsword are its two crossguards.

Duplicate does nothing visible on its own: the copy sits exactly on top of the
original. It is the first half of building a repeated part — duplicate three
times, then turn each copy 90° with Shift + X/Y/Z, which is how a four-flanged
mace head is made out of one well-fitted flange.

**A mirror needs no plane recomputation at all.** Reflecting through the plane
`axis = 0` negates one component of every vertex and of every normal, and the
dot product of two reflected vectors equals the dot product of the originals —
so each plane's support distance, and with it its stored `w`, comes out
identical. That holds whatever convention the file follows, so a mirror cannot
quietly change a hull's sign in either direction. A reflection reverses
orientation, and a convex hull has no winding to reverse: the vertices are a
set and the planes are stated outright.

### Attaching

Both spells, and the capsule below, need to add a shape to the collision that
is already there. The rules are the ones `Create Convex Shapes` follows at its
own write site — an existing `bhkListShape` gains a member, a lone shape is
wrapped in a new list together with the newcomer, and `Num Filters` is kept in
step with `Num Sub Shapes`.

That code is inline in `spCreateCVS::cast` and relied on by the whole
generator, so it is **reproduced** in `acpAttachBeside()` rather than
refactored out of it — the same call this fork already made once, for the
combine prompt. A new list's `Material` is copied from the shape that was
already there, never defaulted.

Block numbers shift when a block is inserted, so every number is taken fresh
from a `QPersistentModelIndex` at the moment it is used.

If nothing in the file references the shape the new one was made from, it is
left in the file attached to nothing and a message says so, rather than being
silently dropped or guessed at.

## Fitting a capsule to a selection (ALPHA 14)

**Havok -> Create Capsule from Selection**, beside *Create Convex Shape from
Selection* and reached the same way: paint, then right-click the shape or the
node it hangs off.

Painting could only ever make hulls, which left the one part of a weapon that
is always a capsule — the haft, the grip — as the one part painting could not
build.

The axis is the dominant eigenvector of the painted cloud's covariance matrix,
found by cyclic Jacobi rotation on the 3x3. Jacobi rather than anything
cleverer because the matrix is 3x3 and symmetric, so it always converges, has
no pivoting to get wrong and needs no library.

### The radius is inscribed, not enclosing

Deliberately the opposite of the rule hulls follow. A grip is a narrow waist
between a pommel and a guard; `WORKFLOW.md` names a fat capsule as the defect
outright, and records that enlarging one to cover the handle put collision
*outside* the handle, which is what the player actually feels. So the suggested
radius is the **smallest** perpendicular distance from the fitted axis to a
painted vertex: the largest capsule that still fits inside.

It is only suggested. One stray vertex near the axis — an end cap's centre
point is the classic one, and it has cost this project a build before — drags
the minimum down with nothing on screen to say so. The dialog therefore prints
the smallest, median and largest distance together and lets the number be
overridden before anything is written.

### The end points are the painted extent

Not pulled in by the radius. Havok caps a capsule with a hemisphere at each
end, so the shape does reach a radius past them — into the pommel and the
guard, which have collision of their own. That matches what `build_sword` does
with its seams.

And it is the whole reason this is worth having. `WORKFLOW.md` records that the
pommel seam is cut *below* the pommel's flare, so the fitted capsule comes out
**short** of the part the hand closes on, with a manual `nifcoll
capsule-endpoints` step to fix it afterwards — and that **two attempts to
detect the grip tube numerically were both backed out** for returning nonsense
on three of five swords. Painting it is that detection, done by eye.

The material is copied from the collision already on the weapon, through the
root shape or, when that is a list, its first member. Never defaulted: the
material is chosen per weapon, and a default here is how a dagger material ends
up on an axe. If the node carries no collision at all, the capsule is created
unattached with NifSkope's default material and a message says both things
outright.

As with a hull, the selection **stays painted** afterwards.

## Headless mode and the three CLI operations

Normally NifSkope is a window you click in. **Headless mode** — `--no-gui` plus
a command — runs the same program with no window: it opens the file, applies
one operation, saves and exits. Upstream added it in June 2026 and it is still
unreleased, present only in `develop` builds, which is why tagged NifSkope
releases ignore the flag.

What it buys you is that a mesh edit becomes something you can *type*, and so
something that can be run over a folder, scripted, or handed to an AI assistant
rather than performed by hand in the GUI. The work this fork exists for has
exactly that shape: hundreds of weapon meshes needing the same small edit.

This fork adds three operations to upstream's fourteen:

```
--SetEffectShaderEmission <path>   follows the named block's Shader Property
                                   link, requires a BSEffectShaderProperty,
                                   and zeroes Base Color RGB and Base Color
                                   Scale, keeping the colour alpha and the
                                   rest of the shader data
--RemoveBranch <path>              removes the named block and its
                                   descendants, then runs NifSkope's block
                                   reordering before saving.  Skips missing or
                                   duplicate names, non-removable blocks, and
                                   branches with shared descendants
--BlockName <name>                 names the target block for both of the
                                   above.  Exact and case-sensitive
```

Both take a NIF path or a folder processed recursively, and **overwrite input
files in place**. The motivating case was stripping ENB particle-light nodes
and their emission from Skyrim meshes.

Three traps worth stating plainly, because an assistant running these
unattended will hit all three:

* There is **no dry run and no backup**. A folder argument recurses. Point it
  at copies.
* `--BlockName` matching is exact and case-sensitive, and a near-miss **matches
  nothing rather than erroring**. It prints `Skipped (named block not found or
  name is ambiguous)` instead of `Saved (...)`, but **exits 0 either way**, so
  the exit code alone cannot distinguish a no-op from a successful edit. Capture
  stdout and check for `Saved`. Verified against the ALPHA 7.1 build.
* The exe is **GUI-subsystem**, so it cannot write to the console that launched
  it. Run it directly and `--no-gui` appears to do nothing. Redirect output to
  a file, or use a wrapper script.

These three were written by **Codex (OpenAI)**, not by Claude. They lived only
as an uncommitted working-tree edit plus a patched binary until being committed
to the `cli-headless-ops` branch.

## Rotation axes: R / P / Y are X / Y / Z

Block Details labels a rotation `R`, `P`, `Y`. Those are fed from
`toEuler(x, y, z)` in that order, so **R = X, P = Y, Y(aw) = Z**. Verified from
source rather than assumed: `fromEuler(x, 0, 0)` produces a pure X rotation, and
so on for the other two.

Note that the comment at `src/data/niftypes.h:1221` describes this with R and Y
swapped. The comment is wrong; the code is right.

## Implementation notes

Four things here were not obvious, and each cost a build to find.

**`GLView` is a `QOpenGLWindow`, not a widget.** It only receives key events
while the viewport itself has focus — but selecting a collision block puts focus
on the Block List. Without intervention the arrows moved the tree selection, and
holding a letter fired the tree's type-ahead search, which could change the
selected block out from under the edit. Fixed with an application-level event
filter (`qApp->installEventFilter`), which sees the keys wherever focus is.

**Window-level `QAction` shortcuts are dispatched before the focused widget sees
a key.** Bare `Z` was bound to View → Center Viewport, so Z did nothing while X
and Y worked. That one was fixed by deleting the shortcut from `nifskope.ui`; the
menu item itself remains. **This is the cruder of the two fixes, kept only
because it already shipped.** The better fix, used later for `L`, is to accept
`QEvent::ShortcutOverride`, which cancels the shortcut for that one keypress and
leaves it working the rest of the time. Use that for any future clash.

**Keys are claimed only when they would actually do something.** `L` is the Left
View shortcut and `W` is camera-forward; both keep working normally and are taken
over only while a block the nudge can edit is selected. `nudgeWouldClaim()`
answers that question for a key that is not yet held, which is what the
`ShortcutOverride` path needs.

**Ctrl needed a hole in the modifier guard.** The event filter passes Ctrl and
Alt straight through so menu commands keep working. Ctrl+L needed an exception,
kept deliberately narrow: Alt still bails unconditionally; the exception is
capsule-only, since allowing it on a box would make Ctrl+L there behave silently
like plain L; and Ctrl+arrow is taken only while an edit is live. Checked before
building that nothing is shadowed — NifSkope's only Ctrl bindings are `Ctrl+F9`,
`Ctrl+Alt+S` and the standard Undo/Redo/Save/New/Copy/Paste. Ctrl state is stored
in a member rather than read from the event, because `nudgeTick()` runs on the
frame loop and has no event to ask; it is assigned before any early return, and
on the release of Ctrl itself it is read from the key rather than from
`modifiers()`, which no longer reports a modifier that is being released.

### A trap worth repeating

`Matrix` is **row-major** `m[row][col]`. `Matrix4` is OpenGL **column-major**
`m[col][row]`, so a translation lives at `m[3][0..2]`. Mixing them up silently
transposes a rotation — no error, just a wrong result.

## Files changed

| file | change |
|---|---|
| `src/glview.h` | nudge key enum, step constants, ramp state, `eventFilter` declaration; region brush and grow declarations |
| `src/glview.cpp` | the whole feature: key mapping, event filter, `nudgeWouldClaim`, `nudgeActive`, `nudgeApply`, `nudgeTick`, frame-loop hook; the region brush, the grow operations, and the ID-image split out of `indexAt` |
| `src/gl/glscene.h` | `SelRegion`, and the region selection itself (shape, faces, brush radius, crease angle) |
| `src/gl/glscene.cpp` | clears the selection on load and on leaving the mode; draws the overlay |
| `src/gl/glshape.h` / `.cpp` | `drawRegionSelection`: the selected faces, as coalesced runs |
| `src/main.cpp` | window title: `NifSkope R` plus a build marker; and the three headless CLI operations |
| `src/spells/havok.cpp` | `spCylinderToConvexHull`, the cylinder-to-hull spell; `spCVSFromRegion`, the hull-from-selection spell |
| `src/nifskope_ui.cpp` | the Collision Region action, in the same exclusive group as Select Object / Select Vertex |
| `src/ui/nifskope.ui` | removed the bare `Z` shortcut from `aViewCenter`; added `aSelectRegion` |
| `NifSkope.pro` | `TARGET = NifSkopeR` |
| `acpbuild.sh` | build helper |

`src/glview.cpp` carries almost all of it and is the only substantial change.

## Telling builds apart

The title bar reads `NifSkope R …` and ends with a marker naming the feature
set, currently:

```
[ACP ALPHA 13.1 - collision: Select Collision Region paints faces (drag, Ctrl erase, B grow, [ ] brush size) and builds a hull from them; right-click a cylinder to bake it into a convex hull; nudge R radius, L len (Shift/Ctrl one end), L/W/H box, X/Y/Z move + Shift rotate, cylinder X/Y/Z/W per vertex (Shift=A, Alt=B)]
```

If that marker is absent it is a stock build and none of this works. The marker
exists because a stock build and a fork build are otherwise indistinguishable on
screen, which wasted a test round early on.

`setApplicationName` is deliberately **not** changed — it keys the QSettings
path, and changing it would orphan existing settings.

## Building

Standard upstream build (MSYS2 UCRT64, qmake6, g++). Three traps, none of which
produces an error that points at its own cause:

1. **MSYS2's first launch** only runs its own setup and exits. Run it once and
   let it finish before trying to install anything.
2. **`COMSPEC` must be exported**, or qmake's compiler probes return empty and
   the build fails with no useful message.
3. **The build tree cannot live under a path containing spaces.** qmake emits a
   post-link step that leaves the project path unquoted.

Two DLLs the build does not deploy: `libz-1.dll` from the toolchain, and
`lib_coacd.dll`. CoACD is loaded at runtime by name rather than linked, so
nothing is missing at link time and the exe starts fine — the failure appears
only when a spell that uses convex decomposition runs, as "Failed to load CoACD
library". Copy it next to the exe; `QLibrary` searches the application directory.

Also note the target is `NifSkopeR`, with no space. A target named
`release/NifSkope R.exe` cannot work — it appears as a bare make target and make
splits targets on whitespace. The space exists only in the window title.

## Version history

| build | change |
|---|---|
| ALPHA 1 | first fork build; no feature yet |
| ALPHA 2 | arrow-key nudge: C radius, X/Y/Z translate; build marker added |
| ALPHA 3 | Shift + X/Y/Z rotation; renamed to NifSkope R |
| ALPHA 4 | keys claimed application-wide, so focus no longer matters |
| ALPHA 5 | `bhkBoxShape` dimensions on L / W / H |
| ALPHA 6 | radius moved from C to R; L lengthens a capsule |
| ALPHA 7 | Shift+L / Ctrl+L grow one end of a capsule |
| ALPHA 7.1 | headless CLI operations merged in from `cli-headless-ops` |
| ALPHA 8 | every capsule key applies to `bhkCylinderShape` too |
| ALPHA 9 | cylinder position edited per vertex: X/Y/Z/W, Shift = Vertex A, Ctrl = Vertex B |
| ALPHA 9.1 | fixed the camera spinning on after a nudge: claimed arrows no longer share the camera's rotate bits |
| ALPHA 10 | cylinder `Vertex B` moved from Ctrl to Alt, freeing Cut/Redo/Undo |
| ALPHA 11 | right-click a `bhkCylinderShape` and bake it into a `bhkConvexVerticesShape` |
| ALPHA 12 | paint a region of a mesh and build one hull from it: brush, grow to crease, grow to island |
| ALPHA 12.1 | region select toggles off and keeps its selection; middle-button pan can no longer be starved by a stale button bit |
| ALPHA 12.2 | a click takes only what the brush covers; the mesh shows its edges while the mode is on; the hull is built by `Create Convex Shapes` itself |
| ALPHA 12.3 | fixed two heap-corrupting crashes in hull generation: a `Shape` written after the scene freed it, and a NaN hull vertex that left the vertex merge indexing out of bounds. Stage timings print to the Messages window |
| ALPHA 12.4 | a painted selection survives the hull built from it, and the scene rebuild that follows; it clears only on request |
| ALPHA 12.5 | the selection is identified by block number rather than a persistent model index, so it really does survive the build; the redundant "combine or replace?" question is gone |
| ALPHA 12.6 | existing collision is drawn light blue and translucent while region select is on, whether or not Show Collision is enabled |
| ALPHA 12.7 | the selection finally does survive the build: a shape that has not loaded its geometry yet no longer counts as a changed shape. `Create Convex Shapes` is hidden while region select is on |
| ALPHA 12.8 | the timing line reports Preprocess Mode and Resolution |
| ALPHA 12.9 | the timings write themselves to `acp-log.txt` beside the executable, timestamped, with nothing to switch on |
| ALPHA 13.0 | CoACD runs on a worker thread behind a progress dialog that names its stage and can be cancelled; its warnings are no longer discarded |
| ALPHA 13.1 | optional `Reorder blocks on save`, in Settings -> General -> NIF, off by default |
| ALPHA 13.2 | the painted vertex count in the corner of the view |
| ALPHA 13.3 | the toolbar button is named `Collision Region`; a press that does not paint says why |
| ALPHA 14 | a hull moves, turns and scales as a unit (X/Y/Z, Shift+X/Y/Z, S); right-click a hull to mirror it across X/Y/Z or duplicate it; a painted selection can be fitted with a capsule as well as a hull |

## Not done

* The mouse-drag path (`transformItem`) still rejects bhk blocks. Only the
  keyboard route was built.
* No undo integration. Upstream's drag transforms do not support undo either.

## Licence and attribution

Unchanged from upstream: the NifSkope 3-clause BSD licence in `LICENSE.md`.

The collision-editing changes were written by Claude (Anthropic) working with the
repository owner, over the build series above.
