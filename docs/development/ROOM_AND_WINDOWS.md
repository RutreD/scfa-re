# The room and the launcher's windows: one design

> **This page is a proposal and waits for the maintainer's yes in [#1429](https://github.com/Draiget/scfa-re/issues/1429).** Nothing of it is built, and no screen changes before that. [Open questions](#open-questions) lists what has to be decided.

## What it is for

A player sees the room before every game. The map should be the largest thing in it, what belongs to one decision should stand together, and every window of the launcher should open, move and close by the same few rules, on a phone as on a television.

All sizes here are units of the interface: one unit is one pixel at an interface size of 100 %.

## The room

Three parts, in the order in which one decides, and one line at the bottom to start:

1. **The map**, as large as the window allows, with *Change map*, its name and its size under it.
2. **Players**: one line for each place.
3. **Rules**: one line for each rule, with its value.
4. A game with others also has a **chat**.

### Skirmish

![The Skirmish room at seven display sizes](../images/room/skirmish.svg)

### A game with others

![The room of a game with others at seven display sizes](../images/room/with-others.svg)

### Sixteen places

![The room with sixteen places at seven display sizes](../images/room/sixteen-seats.svg)

The pictures show places and sizes, not the look: colours, frames and fonts stay those of the launcher. Where a text would be too small to read in the picture, a bar stands for it. They are drawn from the numbers of the next section, and screenshots take their place once the room is built.

### How the space is shared

Each part has a least and a most width. The room takes the first row of this table that fits, so no list of display sizes is needed.

| Arrangement | When | What the map gets |
|---|---|---|
| Map; players over rules | players and rules fit under each other, with lines of at least 26 units | the whole height, or the width that players leave |
| Map; players; rules beside them | they do not fit under each other, and the map stays at 360 units or more | the same, less the column of rules |
| Players, map, rules and chat in turn, under tabs | anything smaller, and phones | the whole space while it is chosen |

| Part | Least width | Most width | Grows |
|---|---|---|---|
| Map | 360 | the height that is left | always first |
| Players, Skirmish | 430 | 560 | with its text, up to 1.5 times |
| Players, game with others | 560 | 700, for the delay and the state of each player | with its text, up to 1.5 times |
| Rules in a column of their own | 320 | 440 | with its text, up to 1.5 times |
| Chat | 320 | 520 | last |

- **Players and rules grow as a whole**, text, lines and buttons together, when a large window has room for it. Their lines are read from the same distance as the map.
- **The chat has a column of its own** when 320 units are left. When not, it takes turns with the rules, and its tab counts the messages that were not read. #1429 puts it under the map; there it would take its height from the map at every size.
- **What nothing needs stays outside the room**, the same on both sides. No box is stretched to fill it.
- The head has 48 units, the line under the map 44, the bottom line 56; 16 units at the edges and 12 between the parts.

What this gives:

| Display | Map today | Map in this design | Share of the display |
|---|---|---|---|
| 1280x720 | not measured | 516 x 516 | 29 % |
| 1920x1080 | 491 x 491, 12 % | 876 x 876 | 37 % |
| 2560x1440 | not measured | 1236 x 1236 | 41 % |
| 3440x1440 | not measured | 1236 x 1236 | 31 % |
| 3840x2160 | 19.8 % | 1956 x 1956 | 46 % |
| 55 inch television, 3840x2160 at 300 % | not measured | 516 x 516 units | 29 % |
| Phone, 912x410 units | not measured | under its own tab | |

Today's numbers are measured in a picture of the Skirmish room: at 1920x1080 in one of the present version, at 3840x2160 in the picture of #1429, where the map has 860 of 2576 points in width. A television has 300 % at 4K by [Resolution and size](../graphics/RESOLUTION_AND_SIZE.md), so it shows the 1280x720 arrangement, three times as large.

### Players

- **One click anywhere on a line opens its panel at the click**, whoever sits there. The panel has everything of that place: who, faction, colour, team, income bonus, swap, close, remove.
- **An open place is one quiet line**, *+ player or AI*.
- **A taken line** begins with its colour and has the faction's sign.
- Pointing at a line marks its place on the map, and the other way round.
- *Fill with AI* stands in the title of the list.
- **Observers** are the last line of the list, with their names, only while there are any. A click opens the panel with what can be done with each.

### Rules

Each rule is one line: its name at the left, its value at the right. The whole line takes the click.

| Line | Value | Opens |
|---|---|---|
| Start positions | Fixed, Random, ... | a list |
| Weather and time | Clear, 14:00 | a window |
| Mods | the first names, then a number | a page |
| Restrictions | none, or how many | a page |
| Unit cap, victory, share | the value | a list |
| *3 changed options* | All | a page |

An option that has its standard value has no line of its own; *All* shows them. Someone who does not host sees the same lines without the click.

### Every button has one group

| Group | Buttons | Place |
|---|---|---|
| Who plays | a place's panel, Fill with AI, the observers, Reconnect at a player's delay | the list of players |
| What I do myself | Observe or Take a slot, Auto (takes the next free place) | the bottom line, beside *Launch game* |
| On which map | Change map, the map's name, its start places, Try again when it could not be loaded | the map and the line under it |
| By which rules | start positions, weather and time, mods, restrictions, options; Only changed is the state that the list always has | the rules |
| The whole setup | presets, Save, Load save | the head; Load save at the bottom left |
| Start or leave | Launch game or Ready; Leave; Main menu, which shows the launcher while the room stays open | the bottom line, the last two at the left |

*Launch game* is the only bright button. While it cannot be pressed it says what is missing: *Waiting for Bob*, *Two players on one place*. *Classic view* moves to the launcher's options, see [Open questions](#open-questions).

## Surfaces

Five kinds, and no other. A screen names the kind and never a size or a duration.

| Kind | For | Size | Opens | Closes by |
|---|---|---|---|---|
| **List** | one value out of a few | as its content, at most 420 wide and 12 lines high, then it scrolls | at the click, at once | a choice, Esc, a click elsewhere |
| **Panel** | several values of one thing | as its content, at most 420 wide | at the click, drops 8 units in 0.16 s | Esc, a click elsewhere; what was changed counts at once |
| **Question** | yes or no, one line to fill in, a notice | 520 wide | in the middle, rises 16 units in 0.2 s, the rest darkens | its buttons, Esc for the harmless one |
| **Window** | one task of its own with something to choose from | 760 wide, 1100 with a picture beside a list; at most the display less 48 units | as a question | its buttons, Esc, the cross |
| **Page** | a place to stay in: a map, mods, options | the whole launcher or the whole room | from the right, 24 units in 0.22 s | Back, Esc |

- All of them leave in 0.14 s.
- **Esc closes the topmost one**, everywhere. The same for the back button of a phone.
- **On a phone** a list, a panel and a window take the whole width and stand at the bottom edge.
- **Reduce motion** puts every movement at its end at once.
- A page opens over the launcher, never over a window. A window opens a question or a list, never a second window.

### Which action opens what

| Action | Today | In this design |
|---|---|---|
| A place's panel, team, faction, colour | a list beside the slot | panel |
| Change the map | a window of 760, or the column of Skirmish | page, with a picture of each map, search, filters, favourites, played last |
| Start positions, unit cap and other single options | buttons, or the page of options | list |
| Weather and time | a window of 860 | window, 1100 |
| Mods, restrictions, all options | nearly the whole display, moving as a window | page |
| Presets: choose | a window of 860, only for a host | list with pictures, under its button |
| Presets: name one, rename one | a window | question |
| Load a saved game, replays, saves | windows of 640 and 760 | page |
| Host a game | a window of 540 | window, 760 |
| Join by address, password | windows of 460 and 480 | question |
| Invite a friend to the room | a window of 520 by 460 | panel at its button, with the friends and a search |
| Leave, switch rooms, room closed, a preset of keys in place of the present ones, name such a preset | windows of 480 to 540 | question |
| Missing mods, return to a match | windows of 520 and 600 | question, as high as its list |
| Filters of the list of games | a panel | panel |
| Sort a list, number of players, region, language and other single choices of the launcher | lists | list |
| Notifications, the menu of one's own account, invites of Steam | lists | panel |
| Speed and state of a player's connection | a list | panel |
| Host options of a co-op mission | a list | list |
| A player's profile | a window of up to 1200 | page |
| Profiles of this computer | a window of 600 | window, 760 |
| Options of the launcher, key bindings | a page; the capture of a key 560 | page; question |
| Report a player, report a fault, suggest an event | windows of 760 and 860 | window, 760 |
| Reviews of a map | a window of 900 | window, 1100 |
| What is new in an update | a window of 820 | window, 760 |
| Upload a map or a mod, network test | windows of 500 and 620 | window, 760 |

## Presets

One list for Skirmish and for a game with others, in FAF's own list and file, with more in each entry. Presets saved before stay usable.

- **What one holds:** the map, start positions, weather and time, options, mods with their settings, restrictions; for each place whether it is open or closed, which AI sits there, faction, colour, team and income bonus. Of other people it keeps nothing: their places are open.
- **The button in the head** shows the name of the chosen one, and a dot when something was changed since. Its list has for each a small picture of the map, the number of players and the mods. **Last game** is always the first and needs no saving.
- **Save** changes the chosen one; *Save as new* is the last line of the list. Each line has *Rename*, *Duplicate*, *Delete* and *Use for each new room*.
- **Use and Delete ask nothing and can be undone** for 10 seconds, in a line at the bottom of the room.
- **Something is not on this computer**, a map, a mod or an AI: the line says so before it is used, with the download where there is one. The rest is used, and the entry keeps the missing part.

## How it is to be built

1. **Two tables**, one of the surfaces and one of the arrangements, with everything that has a number on this page. A screen asks for a kind and gets size, movement, order and Esc.
2. **The room**, on these two.
3. **Presets with places**, in Skirmish too.
4. **The other screens**, one by one, each with its row in the table above.

An arrangement is worked out when the window, the interface's size or the number of places changes, never in a frame. Movements stay with [the engine's transitions](../../data/scfa/modules/lua/ui/launcher/anim.lua), which run no Lua in a frame. What the lobby does and sends stays FAF's.

Three tests keep it: every screen at every size has no cut text, no overlap and no box larger than its content; no screen has a size or a duration of its own; a preset gives the same room again after a restart.

## Open questions

Where #1429 asks for two things that exclude each other, this page takes one and says so here.

1. **One click more for three things.** #1429 wants a line for each rule, no column for something that is done once, and no more clicks than today.

   | Action | Today | Here | Instead |
   |---|---|---|---|
   | Another map in a wide Skirmish | 1 click, its list is always there | 2: open, choose | *Played last* is at the top of the page. Or the list stays where the map does not get smaller by it, which is so in Skirmish from 2560x1440 on |
   | Start positions | 1 click, four small buttons | 2: the line, the value | The four stay on the line, where the column is wide enough |
   | Classic view | 1 click in the head | 2 or more, in the options | It stays as a link at the bottom |
2. **The chat** beside the players instead of under the map, where it would take its height from the map.
3. **Unused space on wide displays.** #1429 wants a test that refuses space that nothing uses. The map is square and takes the whole height, so on 3440x1440 17 to 38 % of the width stay free, outside the room. The test here refuses empty space inside a box. The other way is a wider room with more in it, such as the list of maps.
4. **How far players and rules may grow.** 1.5 times is chosen so that sixteen places still fit at 2560x1440.
