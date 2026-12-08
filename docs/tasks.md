# Task pages by game (PORTING_PLAN.md M9.1)

The 175 task pages are `DATA/14_<town>_<stop>_<n>.BDF`: 10 towns (`1`–`9`, `A`), 45 stops, 1–10
pages per stop. Each page sets `currentTask` (1–175, its index in `taskPoints[200]`). A stop is one
game; its pages are its levels and variants (other numbers, other layouts) and sometimes a second
game. No two stops share a script.

**Game unit**: the pages of one stop that take the child's answer through the same inputs. The
inputs are read from each page's own script by `tools/tasks.py` (the handlers of the shared group
`grp.grp` — robot, vehicle, counter character — are the same everywhere and left out):

| Input | Meaning |
|---|---|
| `type` | an EditBox: the answer typed, checked by `TextEqalMask`, `Enter` or `OnKeyUp` |
| `keys` | `OnKeyUp` without an EditBox: digit keys, the answer shown in a TextHolder |
| `drag` | `Sprite_Holder.MouseDrop`: sprites dragged and dropped |
| `click-sprite`, `-hotspot`, `-bitmap`, `-video`, `-text`, `-multibmp` | clicks on that component (`-text`: `Text_Holder.ClickOnText`) |
| `draw-region` | `Region_Holder.NewRegion`: a region drawn free-hand |
| `page-click` | `OnLButtonDown`/`Up` on the page itself |

Regenerate the generated columns (pages, tasks, input, `Random`, scenario) with
`python3 -I tools/tasks.py work/iso/DATA` (`--pages` for one row per page). The "Game" column is
written by hand from each script's comments and names (Polish) — **not from playing the pages**;
a unit's pages can differ in their rules (14_2_1's page 3 is another game than its pages 4–9).

## Summary

175 pages, 45 stops, **73 game units, all 73 with a scenario** (2026-12-08; every one identical to
Wine at every shot and in the user data file), and a playthrough through all ten towns to the
diploma (`play_*`, M9.4). By input:

| Input | Units | Pages | With a scenario |
|---|---|---|---|
| type | 12 | 32 | 12 |
| drag | 12 | 38 | 12 |
| click-sprite | 11 | 24 | 11 |
| type+drag | 7 | 10 | 7 |
| type+click-sprite | 4 | 8 | 4 |
| keys | 4 | 5 | 4 |
| click-hotspot | 4 | 12 | 4 |
| keys+click-sprite | 2 | 3 | 2 (`keys_finger`, `keys_figures`) |
| keys+click-sprite+click-video | 2 | 9 | 2 (`keys_write`, `organ_count`) |
| click-text+page-click | 2 | 6 | 2 (`text_click`, `compare_signs`) |
| click-hotspot+click-multibmp | 1 | 6 | 1 (`dots_click`) |
| draw-region+page-click | 1 | 4 | 1 (`region_sets`) |
| keys+drag | 1 | 3 | 1 (`keys_tram`) |
| click-sprite+page-click | 1 | 3 | 1 (`clock_tools`) |
| click-bitmap | 1 | 3 | 1 (`bitmap_crates`) |
| click-sprite+click-bitmap | 1 | 2 | 1 (`coins_pay`) |
| type+click-video | 1 | 1 | 1 (`video_magic`) |
| keys+click-hotspot | 1 | 1 | 1 (`keys_fruit`) |
| drag+click-hotspot+page-click | 1 | 1 | 1 (`drag_seeds`) |
| click-sprite+click-hotspot | 1 | 1 | 1 (`candles_color`) |
| click-hotspot+click-video | 1 | 1 | 1 (`video_hotspot`) |
| click-bitmap+click-video | 1 | 1 | 1 (`video_bitmap`) |
| drag+click-hotspot | 1 | 1 | 1 (`cards_wheel`) |

`Random` in a page's own code (OnOpenPage and OnTimer included): 45 units. Some draw the problems
(`UstawDzialania` in towns 8–A, 14_7_3's bricks, 14_7_5's `LosujDzialania`), others what comes
next or where things go (which part blinks, which fruit is asked for, where a brick falls). A
scenario needs the seed: Wine's run traces MSVCRT `srand` and the port uses that seed. Input that
depends on it is read from the port during the Wine run (`tools/wine/scenario.py`): typed text
`{VARIABLE}`, sums and products of variables, `{mask:maska}` (what an EditBox mask expects); a
`when {…}OPN` condition before any step (nested for several); and click or drag coordinates
`{@Sprite_Holder.N.x+12}`, a sprite's place at the moment of the press (falling bricks, a parade,
a conveyor), or `{@Sprite_Holder.N.hx}`, a point to press on its picture (fluttering cards,
fish). Pages that draw with `Random` on every timer tick lose step with Wine's slower timer after
some seconds (`flash_items`, `bitmap_crates`: kept short).

## Units

| Stop | Pages | Tasks | Input | Game | Random | Scenario |
|---|---|---|---|---|---|---|
| 14_1_1 | 1 | 1 | drag | tools dragged into the right crate (hammers, saws, screwdrivers) |  | tools_crates |
| 14_1_1 | 2 3 4 5 | 2 3 4 5 | draw-region+page-click | a set drawn free-hand around the tools of one kind (a wrong region is rejected) |  | region_sets |
| 14_1_2 | 1 2 3 | 6 7 8 | click-bitmap | a building rebuilt: a click on the crate, the blinking missing part (roof, tiles) flies into place | WskazFragmentDoOdbudowy | bitmap_crates |
| 14_1_3 | 1 | 9 | click-sprite | a party: the uninvited guests clicked and thrown out |  | party_guests |
| 14_1_3 | 2 | 10 | click-hotspot+click-video | nine figures before nine pillars: a figure picked (its video), then its own pillar (hotspot), it walks in |  | video_hotspot |
| 14_1_3 | 3 | 11 | click-bitmap+click-video | figures and doors with hats: a figure picked (video), then the door with its hat |  | video_bitmap |
| 14_2_1 | 0 1 2 | 12 13 14 | click-sprite | the round stones clicked into the wheelbarrow (the pyramid and others are wrong) |  | stone_click |
| 14_2_1 | 3 4 5 6 7 8 9 | 15 16 17 18 19 20 21 | drag | page 3: things from a conveyor dragged onto shelves by colour and shape; pages 4–9: stones dragged into two overlapping sets |  | sets_drag, sets_solve |
| 14_2_2 | 1 2 3 | 22 23 24 | click-sprite | two conveyors: the right items (green / of one shape) clicked as they pass |  | conveyor_pick |
| 14_2_2 | 4 5 6 7 | 25 26 27 28 | drag | the item shown in a window dragged to its area | Sprite_Holder.EndAnimation | window_items |
| 14_2_3 | 1 2 3 4 5 | 29 30 31 32 33 | drag | fish dragged into two nets or their overlap (sets) | KierujRybke, RuszRybki, Sprite_Holder.InPlace | fish_nets |
| 14_2_3 | 6 7 8 9 | 34 35 36 37 | click-hotspot | snails sent into the right cave by clicking the cave | Sprite_Holder.InPlace | snails_caves |
| 14_2_4 | 0 1 2 3 4 | 38 39 40 41 42 | click-sprite | items flashing one by one clicked into the wheelbarrow before they fade | PokazElement, RandomTable | flash_items |
| 14_2_4 | 5 6 7 8 9 | 43 44 45 46 47 | click-hotspot | lifts: a floor clicked, items and barrels ride the lifts to their windows |  | lifts_floors |
| 14_3_1 | 1 2 3 4 5 | 48 49 50 51 52 | drag | a table laid: cups onto saucers, eggs into cups, flowers into the vase (pairs dragged together) |  | table_pairs |
| 14_3_2 | 1 2 4 5 6 | 53 54 56 57 58 | drag | water melons dragged to the figures, one each (one-to-one) | RozmiescCiastka | melons_figures |
| 14_3_2 | 3 | 55 | click-sprite+click-hotspot | candles coloured: a paint pot chosen (the brush cursor), the candles of that colour clicked; then their number chosen |  | candles_color |
| 14_3_3 | 1 | 59 | click-sprite | a cake machine: the conveyor switched so each figure gets its share |  | cake_machine |
| 14_3_3 | 2 3 | 60 61 | drag | croissants, pears and burgers dragged into rows on shelves (rows of a given count) |  | shelf_rows |
| 14_3_4 | 1 2 3 | 62 63 64 | click-sprite | a pipeline built round the stones by clicking pipe pieces; then a question: how many pipes were used |  | pipes_build |
| 14_4_1 | 1 2 3 | 65 66 67 | click-sprite | a machine moved along containers, balls dropped or sucked up until each holds its number | ZmienStanMaszyny | ball_machine |
| 14_4_2 | 0 1 | 68 69 | keys+click-sprite | a digit written (1 on page 0) with its key into the grid (TextHolder), clicks on the finger |  | keys_finger |
| 14_4_2 | 2 3 4 5 6 7 8 9 | 70 71 72 73 74 75 76 77 | keys+click-sprite+click-video | cakes eaten and counted: a digit key answers, clicks on the cake and the video |  | keys_write |
| 14_4_3 | 1 | 78 | drag | flowers dragged into beds by type |  | flower_beds |
| 14_4_3 | 2 3 4 | 79 80 81 | click-sprite+page-click | measuring: a crane carries a tool along the ruler, its length clicked on the dial (a pixel map) | PokazElement | clock_tools |
| 14_4_4 | 1 3 | 82 84 | drag | numbers dragged from the basket into the boxes on the shelf (the voice counts) | LosujPolozenia | numbers_shelf |
| 14_4_4 | 2 | 83 | drag+click-hotspot+page-click | seeds dragged into their jars, then the jar numbers clicked on a dial (a pixel map) |  | drag_seeds |
| 14_4_5 | 1 | 85 | click-hotspot | sacks sorted by clicking the board (the sack rides behind the curtain) | RuszWorek | sacks_board |
| 14_5_1 | 1 | 86 | keys | animals run past: their number typed as keys | RuszZwierzeta | animals_count |
| 14_5_1 | 2 | 87 | keys+click-hotspot | fruit: the fruits of one kind found (clicks), their number typed | DajBiezacyOwoc | keys_fruit |
| 14_5_2 | 1 | 88 | keys+click-sprite | figures of one kind found by clicking, their number typed | DajBiezacaFigure | keys_figures |
| 14_5_2 | 2 | 89 | keys | windows open one by one: what is inside counted, the number typed | DajBiezacaZawartosc | windows_count |
| 14_5_3 | 1 | 90 | keys+click-sprite+click-video | an organ: the notes heard counted, the number typed (clicks on the keyboard video) | OnKeyDown, OnOpenPage, Sprite_Holder.MouseClickOnDown | organ_count |
| 14_5_3 | 2 | 91 | keys | birds call: the calls counted, the number typed (two-digit answers) |  | keys_count |
| 14_5_4 | 1 | 92 | drag | figures dragged into two trams |  | trams_twenty |
| 14_5_4 | 2 3 4 | 93 94 95 | keys+drag | figures dragged into two trams, then spoken questions answered with digit keys |  | keys_tram |
| 14_5_5 | 1 | 96 | click-sprite | trays: tens and units counted, the answer entered on a pop-up keypad (clicks) |  | trays_keypad |
| 14_5_5 | 2 | 97 | drag+click-hotspot | number cards (leaves) falling at random places dragged into the wheel, then painted (tens and units) | PoczatekGry, Sprite_Holder.InPlace | cards_wheel |
| 14_5_6 | 1 | 98 | click-sprite | chameleons: the dots on each counted, the answer on a pop-up keypad | OnOpenPage | chameleon_keypad |
| 14_5_6 | 2 3 | 99 100 | keys | a harvester unloads ears, sheaves and stacks into the barn: the number typed | DajUlozenia | harvester_count |
| 14_6_1 | 1 2 3 4 | 101 102 103 104 | click-text+page-click | comparisons: the sign (<, >, =) between two groups clicked in the text | OnOpenPage | text_click |
| 14_6_2 | 1 2 3 4 | 105 106 107 108 | drag | a balance: items dragged onto the pans until both sides compare as asked |  | balance_pans |
| 14_6_3 | 1 | 109 | drag | pencils measured on the ruler and dragged to their place on the shelf |  | pencils_shelf |
| 14_6_3 | 2 3 | 110 111 | click-text+page-click | comparisons of numbers: the sign clicked in the text | OnOpenPage | compare_signs |
| 14_6_3 | 4 | 112 | click-sprite | signs falling onto three boards: the right sign clicked for each comparison | UstawPorownania | signs_boards |
| 14_6_4 | 1 2 | 113 114 | click-hotspot | a number board: the fields with the asked numbers clicked |  | hotspot_board |
| 14_6_5 | 1 2 3 4 5 6 | 115 116 117 118 119 120 | click-hotspot+click-multibmp | dot to dot: the numbers clicked in order, the picture appears |  | dots_click, robot_help, vehicle_exit |
| 14_7_1 | 1 | 121 | type | treasures on two sides: the sum / difference typed (masked answer) | OnOpenPage | add_treasure |
| 14_7_2 | 1 2 3 | 122 123 124 | type | bugs fly in groups: the sum typed | OnOpenPage | add_bugs |
| 14_7_3 | 1 | 125 | type+drag | falling bricks caught and dragged onto the wall, the sum typed | Sprite_Holder.InPlace, UstawCegly, UstawSkarby | bricks_wall |
| 14_7_4 | 1 2 | 126 127 | type+drag | oars dragged into the boat's holes, the result typed | OnOpenPage | oars_boat |
| 14_7_5 | 1 2 | 128 129 | type | items bounce into a crate: the addition typed | LosujDzialania, OnOpenPage | add_crate |
| 14_8_1 | 1 2 3 4 | 130 131 132 133 | type | apples grow and fall: additions and subtractions typed (Enter) | UstawDzialania, UstawPolozenieJablek | apples_sums |
| 14_8_2 | 1 | 134 | type+drag | blocks dragged into rows of five on a board, the result typed | NastepneDzialania | blocks_row |
| 14_8_2 | 2 3 4 | 135 136 137 | type | subtraction: the colour runs out, the results typed digit by digit |  | edit_solve |
| 14_8_3 | 1 2 3 | 138 139 140 | type+drag | a fence built from 1–4-picket pieces (dragged), the number typed | Sprite_Holder.MouseDrop, UlozSztachety | fence_pieces |
| 14_8_4 | 1 | 141 | type+drag | pizza pieces dragged onto the plates of the figures, the share typed | UlozTalerzyki | pizza_plates |
| 14_8_4 | 2 3 | 142 143 | type | water pumped: falling sacks, the subtraction typed | UstawDzialania | sacks_sum |
| 14_8_4 | 4 | 144 | type+click-sprite | counting in steps: green and blue buttons pressed, the next number typed | UstawDzialania | steps_count |
| 14_8_5 | 1 2 3 | 145 146 147 | type+click-sprite | a shop: coins clicked from the drawer to pay, the change typed | OnOpenPage, SprawdzRozwiazanie | shop_change |
| 14_9_1 | 1 | 148 | type+click-sprite | a calculator race: add / multiply buttons clicked, the result typed against the robot | UstawDzialania | calc_race |
| 14_9_1 | 2 | 149 | type | books fall onto the shelf: the price (zł, gr) typed | UstawDzialania | mult_bombs |
| 14_9_1 | 3 | 150 | type+click-video | multiplication: the wizard clicked once per group (his spell video), then the check button; the sum shows in the EditBox | PoczatekGry, Sprite_Holder.EndAnimation, UstawDzialania | video_magic |
| 14_9_2 | 1 2 3 4 | 151 152 153 154 | type | books on three shelves: the total (zł, gr) typed | NastepneDzialanie, UstawDzialania | mult_books |
| 14_9_3 | 1 2 3 | 155 156 157 | type | rockets and cocoons: the multiplication typed | UstawDzialania | mult_rockets |
| 14_9_4 | 1 2 3 4 5 | 158 159 160 161 162 | type | balls fall into cocoons: the multiplication / price typed | UstawDzialania | mult_balls |
| 14_A_1 | 1 | 163 | type+drag | division: balls dragged onto the plates, the quotient typed (masked) |  | mask_solve |
| 14_A_1 | 2 3 | 164 165 | type | roses bloom in beds: division with remainder typed | UstawDzialania | div_roses |
| 14_A_2 | 1 2 3 | 166 167 168 | type+click-sprite | holes hissing: the holes clicked shut, division with remainder typed | UstawDzialania | type_holes |
| 14_A_2 | 4 | 169 | type+drag | figures dragged into 5- and 2-seat wagons, the division typed | UstawDzialania | wagons_division |
| 14_A_3 | 1 2 | 170 171 | type | fruit in barrels: division with remainder typed | UstawDzialania | div_barrels |
| 14_A_4 | 1 2 | 172 173 | click-sprite+click-bitmap | paying a price: coins of one kind clicked onto the counter (a click there takes one back), the check button | UstawDzialania | coins_pay |
| 14_A_4 | 3 4 | 174 175 | click-sprite | beads and coins: the price paid for the chosen number of beads | UstawDzialania | beads_money |

## Next

Every unit has a scenario. A unit's other pages (levels with other numbers or layouts) are played
only where a scenario goes on to them; the playthrough (`play_01_town1` … `play_14_exit`) solves a
task in each town and finishes from a prepared file. Left: the pages no scenario reaches (most
later levels), as M10's players report them.
