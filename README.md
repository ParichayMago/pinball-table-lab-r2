# Pinball Table Lab

A playable pinball workbench for tuning a repeatable shot on a small table.

fixtures/table.json describes the bounds, ball, two flippers and three bumpers in table coordinates.

## Run

Needs GTK 3 development files, a C compiler and make.

    make run                               # opens fixtures/table.json
    ./build/pinball-lab path/to/table.json # any other table

## Using the table

- Drag the ball to choose where the shot starts. The angle and speed stay as
  set, so the same shot can be fired from a new spot.
- Drag the orange handle on the ball to aim and set the speed, or type exact
  values in the Angle and Speed boxes. 0° is straight up the table and negative
  angles aim left. Speed 0 just drops the ball.
- Drag a bumper to move it. This works while the ball is in play too.
- Space (or Launch) plays the shot; pressing it mid-shot replays from the start.
- R (or Reset ball) puts the ball back on its start position. With the ball
  already waiting, it clears the shot lines.
- S (or Save shot) saves the latest shot once it has ended: its path stays on
  the table and it can be replayed. Forget saved takes it off the table again.
- P (or Replay saved) plays the saved shot again, live, on the table as it is
  now.
- B (or Put ringed bumper back) undoes the bumper move that a replay has
  ringed, and replays.
- Left and Right arrows, or Z and /, work the flippers.
- Restore table returns to the layout in the fixture file.

The dotted line is the preview: where the shot goes if the flippers stay at
rest. Rings mark each bumper hit and where the ball leaves the table. The solid
blue line is the path the latest shot actually took, and the violet line is the
shot before it. Both stay on the table after the ball drains and while you move
things, so a change can be compared with what it replaced; the side panel shows
each shot's time and bumper hits.

A saved shot is drawn in green, as a wider line under the latest shot's, and
stays exactly as it was played while bumpers, the ball or the aim change. Move
a bumper and launch or replay: a green ball retraces the saved line in time
with the new shot, so the two can be watched side by side, and afterwards both
lines are on the table. While a shot is saved every line carries a tag in its own
colour saying which shot it is: Saved, Latest (or Replay) or Before. During
play the Saved and Latest tags ride with their balls; otherwise each tag sits
at the end of its line. A dashed green ring shows where a bumper stood for the
saved shot if it has moved since. The latest shot, or the one before, is drawn
once, in green, while it is also the saved shot. Only one shot is saved at a
time: saving another replaces it. It survives R and Restore table, and is gone
when the window closes.

Replaying the saved shot shows what the changes since have done to it. The
replay is a real shot against the bumpers where they stand now, but it leaves
from where the saved shot left, with the saved shot's angle and speed, and the
flippers are worked as they were for the saved shot rather than by the keys. So
nothing but the layout differs: on an unchanged table the replay runs exactly
along the green line, and where its blue line leaves the green one is the work
of whatever was moved. Its tag reads Replay. The ball's start and the aim on
the table are left as they are, so Space still plays the shot set up there.
Bumpers dragged during a saved shot are not part of the recording; the replay
always meets them where they are when it is played.

A white diamond marks the spot where a replay leaves the green line, as soon as
it does. If a bumper is what parted them, because one of the two shots struck
it there and the other did not, or struck it elsewhere, that bumper gets a
white ring where it stands now, and an arrow runs to it from where it stood for
the saved shot: that is the move that changed the shot. The panel says under
the replay's result when it left the line and which of the two struck the
ringed bumper, or that the replay stayed on the green line. The mark belongs to
the replay and goes when another shot is played.

While a bumper is ringed and away from where it stood for the saved shot, one
press puts it back exactly there and replays at once, so the blue line can be
seen rejoining the green one. If more than one bumper was moved, the replay
then runs on to the next one that changes it and rings that. The button is
greyed out, and the panel says why, when the ball's start or another bumper
now sits on the old place.

Every bumper hit is marked on its line with a number: 1 where the ball first
reached a bumper, 2 for the next hit, and so on. The preview's marks are
outlined, and the played and saved shots' marks are filled in their line's
colour. Marks are drawn over the aim handle; a mark that covers the handle gets
an orange ring, and the handle can still be dragged from there.

The physics runs in fixed steps, so the same
start, angle, speed and layout always give the same shot, and an unflipped shot
follows its preview exactly.

The table is exactly what the fixture describes: walls on the sides and top,
an open bottom edge that drains the ball, and nothing between the flippers and
the side walls. Changes made in the window are not written back to the fixture.

## Tests

    make test      # fixture loading, placement rules and physics
    make gui-test  # drives the real window on a private Xvfb display with xdotool
    make check     # both

`make gui-test` needs only Xvfb, xdotool and Python 3. It reads the screen from
Xvfb's framebuffer file, checks the drawing there, and leaves screenshots of
each stage in build/.

## Layout

- src/table.c: fixture loading and the rules for where things may be placed
- src/physics.c: the fixed-step simulation
- src/shot.c: shot lines with their numbered bumper hits and timing, the shot
  preview, and recording what went into a shot so it can be played again
- src/main.c: the GTK window, drawing and input
- src/json.c: a small JSON reader for the fixture
