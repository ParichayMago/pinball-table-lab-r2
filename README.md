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
- Left and Right arrows, or Z and /, work the flippers.
- Restore table returns to the layout in the fixture file.

The dotted line is the preview: where the shot goes if the flippers stay at
rest. Rings mark each bumper hit and where the ball leaves the table. The solid
blue line is the path the latest shot actually took, and the violet line is the
shot before it. Both stay on the table after the ball drains and while you move
things, so a change can be compared with what it replaced; the side panel shows
each shot's time and bumper hits.

Every bumper hit is marked on its line with a number: 1 where the ball first
reached a bumper, 2 for the next hit, and so on. The preview's marks are
outlined, and the played shots' marks are filled in their line's colour. Marks
are drawn over the aim handle; a mark that covers the handle gets an orange ring,
and the handle can still be dragged from there.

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
- src/shot.c: shot lines with their numbered bumper hits, and the shot preview
- src/main.c: the GTK window, drawing and input
- src/json.c: a small JSON reader for the fixture
