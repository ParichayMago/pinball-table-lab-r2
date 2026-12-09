# Pinball Table Lab

A playable pinball workbench for tuning a repeatable shot on a small table.

fixtures/table.json describes the bounds, ball, two flippers and three bumpers in table coordinates.
A bumper is `[x, y, radius]`, or `[x, y, radius, kick]` to give it a kick of
its own in mm/s, from 0 to 2500; left out, the kick is 700.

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
- Click a bumper to select it: it gets four orange corners, and its kick is in
  the panel's Kick box with the number marked, ready to be typed over. Type a
  number, or nudge it 10 mm/s at a time with the Up and Down keys or the box's
  − and + buttons. While a shot is saved, every change of the kick replays it
  at once. A click on the bare table lets go of the bumper.
- Reset kicks gives every bumper the kick it had for the saved shot, in one
  press, and replays.
- Space (or Launch) plays the shot; pressing it mid-shot replays from the start.
- R (or Reset ball) puts the ball back on its start position. With the ball
  already waiting, it clears the shot lines.
- S (or Save shot) saves the latest shot once it has ended: its path stays on
  the table and it can be replayed. Forget saved takes it off the table again.
- P (or Replay saved) plays the saved shot again, live, on the table as it is
  now.
- B (or Put ringed bumper back) undoes the bumper move, or the change of kick,
  that a replay has ringed, and replays.
- Left and Right arrows, or Z and /, work the flippers.
- Restore table returns to the layout and the kicks in the fixture file.

A bumper's kick is the least speed it throws the ball off at. A ball that
bounces off faster than that by itself, at nine tenths of the speed it came in
with, is not slowed, so a kick changes only the hits that arrive slower. The
preview follows the kick as it changes. A number typed in the box and not yet
entered still counts for the next launch or replay; one outside 0 to 2500 is
held to that range.

While a shot is saved, a change made in the Kick box, whether nudged or typed
and entered, replays the saved shot there and then. That replay is not watched
ball by ball: it is played out on the spot, so its whole blue line, the diamond
and ring if it leaves the green line, and the speeds under the box are on the
table at once. Hold an arrow key or the − or + button down and the kick moves
one nudge at a time, with the blue line following it across the table. These
replays take each other's place as the latest shot, so the shot before stays
the one that was there before the kick was touched. P plays the same replay
live. A replay still in play after 8 s of table time carries on live from
there. A shot launched with Space that is still in play when the kick changes
is left to run, with the new kick, and no replay is started; nor does a number
that Space or P itself takes in from the box start one of its own.

So that the kick's drift can be watched as it is nudged, the panel gives,
beside the box, the kick the selected bumper had for the saved shot and how far
the kick in the box now is from it: `saved 700 +190` beside a box reading 890,
`saved 700 −100` beside 600, and `saved 700 ±0` when they are the same.

Once the kick has been changed on more than one bumper, the table shows which.
Every bumper whose kick is not what it was for the saved shot, selected or not,
wears its drift in a dark badge on its middle: +200, −50. Reset kicks, at the
top of the Bumper section, gives all of them the saved shot's kick in one press
and replays at once, as any change of kick does; the badges go, and the replay
is back on the green line unless something else has changed. The button is
greyed out while no kick has drifted. The keyboard stays in the Kick box, so
the nudging can go on from there.

Because a kick only matters for the slower hits, a changed kick can leave a
path exactly as it was. Under the Kick box the panel therefore says how the
ball came off the selected bumper: a row for the saved shot and a row for the
latest shot, named Saved and Replay or Latest as their tags on the table are.
Each row gives the kick the bumper had when that shot left and, for each time
the shot struck it, the speed in mm/s the ball was thrown off at, with the
number that hit carries on the line.
The same speed in both rows means the kick made no difference there, as when
the ball bounced off faster than either kick; different speeds are where the
two paths part. A row fills in as its shot is played. The first three hits on
the bumper are listed and any more are counted. Speeds are given to the nearest
tenth of a mm/s, without the tenth when it is zero.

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
nothing but the layout, where the bumpers stand and how hard each kicks,
differs: on an unchanged table the replay runs exactly along the green line,
and where its blue line leaves the green one is the work of whatever was
changed. Its tag reads Replay. The ball's start and the aim on the table are
left as they are, so Space still plays the shot set up there.
Bumpers dragged during a saved shot, or given another kick during it, are not
part of the recording; the replay always meets them as they are when it is
played.

A white diamond marks the spot where a replay leaves the green line, as soon as
it does. If a bumper is what parted them, because one of the two shots struck
it there and the other did not, or struck it elsewhere, that bumper gets a
white ring where it stands now, and an arrow runs to it from where it stood for
the saved shot: that is the move that changed the shot. The panel says under
the replay's result when it left the line and which of the two struck the
ringed bumper, or that the replay stayed on the green line. The mark belongs to
the replay and goes when another shot is played.

A bumper's kick parts the two shots where both struck that bumper, on the same
spot, and it threw the replay off faster or slower than the saved shot. The
diamond is on that spot, the bumper is ringed where it stands, with no arrow
since it has not moved, and the panel gives its kick now and for the saved
shot.

While a bumper is ringed and away from where it stood for the saved shot, one
press puts it back exactly there and replays at once, so the blue line can be
seen rejoining the green one. If more than one bumper was moved, the replay
then runs on to the next one that changes it and rings that. The button is
greyed out, and the panel says why, when the ball's start or another bumper
now sits on the old place. When the ringed bumper's kick is what changed the
shot, the button reads Put ringed bumper's kick back: it, or B, gives the bumper
the kick it had for the saved shot and replays.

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

- src/table.c: fixture loading and the rules for where things may be placed and
  how hard a bumper may kick
- src/physics.c: the fixed-step simulation
- src/shot.c: shot lines with their numbered bumper hits and timing, the shot
  preview, and recording what went into a shot so it can be played again
- src/main.c: the GTK window, drawing and input
- src/json.c: a small JSON reader for the fixture
