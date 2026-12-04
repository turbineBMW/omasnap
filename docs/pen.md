# Pen mode

This fork adds a pen-first path through Omasnap, for tablets like the
Surface Pro. It stands on the Wayland tablet protocol through Qt, so any
pen libinput knows works the same: hid-multitouch digitizers (Elan, Wacom),
and iptsd's virtual pen on the older Surfaces.

## The flow

1. **Side button.** `contrib/pen-trigger` is a small daemon that watches
   every pen with a side button and runs `omarchy-capture-screenshot` when
   the button is pressed while the pen hovers without touching. It does
   nothing while an Omasnap overlay is already mapped, so the button never
   closes or stacks an overlay. The pen must hover: the screen's digitizer
   reads the side button through the pen's signal, so out of range nothing
   reports it. The Slim Pen's top (tail) button travels over Bluetooth
   instead and works from anywhere; the Hyprland bindings already start a
   screenshot on it, and dragging the region with the pen then gives the
   same pen mode.
2. **Drag the region with the pen.** A region (or a window or fullscreen
   click) chosen with the pen sets *pen mode*: the capture goes straight to
   the editor instead of the clipboard preview, with the pen tool armed.
   Nothing needs to tell Omasnap the capture came from the pen; it sees the
   pen on the press. A mouse-selected capture behaves exactly as upstream.
3. **Mark it up with the pen.** In pen mode:
   - Only the pen draws. A finger on the canvas never does.
   - The pen never grabs a layer: a stroke that starts on another layer
     still draws (a T's stem from its bar, writing inside a box).
   - Hold the side button to select and move layers with the pen; let go and
     it draws again with the tool it had.
   - The eraser end removes every layer it passes over (any edit session,
     not only pen mode); lifting it is one undo step.
   - One finger pans (once zoomed in), two fingers pinch-zoom and pan.
   - A two-finger tap undoes, a three-finger tap redoes.
   - Fingers on the toolbar and popovers still tap their buttons.
   - Palm rejection: while the pen hovers, and for 700 ms after it was last
     used, touches are swallowed until they lift; a gesture the pen
     interrupts stops. Contacts the screen reports as palm-sized are
     ignored too.

## Hold to straighten

Draw with the pen tool, then keep the pen down and still for half a
second: the stroke straightens.

| Drawn | Becomes |
|---|---|
| A rough line | A line layer; within 4° of level or plumb it is levelled |
| A loop | An ellipse layer, or a circle when nearly round |
| A box | A rectangle layer, with sides placed along the drawn sides |
| A triangle or 5–6 sided polygon | A clean polygon (freehand layer, no smoothing) |
| A box or ellipse drawn more than ~15° off level | The same shape, tilted, as a clean freehand path |
| An arc, or an open corner/polyline | A clean arc or polyline |
| Handwriting, scribbles | Stays as drawn |

Keep dragging after it straightens to stretch it: a line's end, or a box's
or ellipse's far corner, follows the pen until it lifts. Lines, rectangles
and ellipses stay ordinary, resizable layers. Only strokes drawn with a pen
straighten; a mouse that pauses mid-stroke keeps its stroke.

The recognizer is `src/shape-snap.cpp`: pure geometry, tested by
`tests/shape-snap-smoke.cpp` with hand-like strokes.

## Installing

```bash
bin/build
install -Dm755 build/omasnap ~/.local/bin/omasnap
make -C contrib/pen-trigger install
systemctl --user enable --now omasnap-pen-trigger
```

`~/.local/bin` comes first on Omarchy's `PATH`, so `omarchy-capture-screenshot`
runs this build. Remove `~/.local/bin/omasnap` to go back to the packaged one.
The trigger needs read access to `/dev/input` (the `input` group).

## Known gaps

- While the pen hovers, the app under it also gets the side button as a
  right-click: a context menu can open and land in the screenshot. If it
  does, remapping the barrel button away from libinput (udev hwdb) would
  remove the conflict at the cost of the pen's right-click.
