# New Season: twenty-nine new GT Mode events

Copy this folder into the game's `mods` folder and the events appear in GT Mode's own league pages. Everything is in
the event files (see "Adding events" in [docs/MODDING.md](../../../docs/MODDING.md)) and the pictures are original.

| League | Event | Races | Cars on the grid |
| --- | --- | --- | --- |
| Beginner | Pocket Rocket Cup | 3 (championship) | 12 |
| Beginner | 32 Roadsters | 1 | 32 |
| Beginner | Midnight Touge | 3 (point to point) | 2 |
| Beginner | No Offers Refused | 4 (championship, 270 PS limit) | 16 |
| Beginner | Elbows Out | 3 (210 PS limit; one at night, two wet) | 32 |
| Beginner | April Showers | 4 (championship, 230 PS limit, changing weather) | 12 |
| Amateur | Chance of Rain | 5 (championship, 450 PS limit, changing weather) | 13 |
| Amateur | Thunder Bowl | 1 | 24 |
| Amateur | Evo v Impreza: Grudge Match | 5 (championship) | 16 |
| Amateur | Expressway Club | 3 | 16 |
| Amateur | Ford v Chevy: Street | 4 (championship, 420 PS limit) | 16 |
| Amateur | Audi Sport quattro Cup | 5 (championship) | 16 |
| Amateur | Drivetrain Wars | 5 (championship, 280 PS limit) | 16 |
| Amateur | Boost v Breathing | 5 (championship, 300 PS limit) | 16 |
| Amateur | Day for Night | 3 (championship; the last one wet, at night) | 16 |
| Amateur | The Gentlemen's Agreement | 5 (championship, Japanese four-wheel drive, 360 PS limit, at night and in the rain) | 16 |
| Professional | Nocturne | 5 (championship, at night) | 16 |
| Amateur | Trial by Water | 2 (championship, wet, by day and by night) | 12 |
| Rally | World Rally All-Stars | 5 (championship) | 6 |
| Rally | Night Stages | 4 (championship, at night) | 6 |
| Rally | Race to the Clouds | 2 (point to point) | 2 |
| Professional | Ford v Chevy: Track | 4 (championship) | 16 |
| Professional | Slicks or Wets? | 5 (championship, changing weather and wet tires in the pits) | 16 |
| Professional | Touring Car Masters | 5 (championship) | 16 |
| Professional | Clash of the Titans | 5 (championship) | 20 |
| Endurance | 24 Minutes of Midfield | 1 (timed; through the night into the morning, with rain about) | 32 |
| Endurance | Into the Night | 1 (15 laps, from day to night, with rain about) | 16 |
| Professional | Monaco in the Rain | 1 (wet) | 16 |
| Professional | The Truly Annoying Race | 1 (200 PS limit) | 32 |

The turning light needs a build that knows `[change]`, the changing weather one that knows `[forecast]`, the league one that knows `[pace]`. The power limits need a build with the `max_power` rule; an older one leaves them out. The last race asks for a build that makes
passing lines where a course has none (Complex String): on an older one its cars drive in one long queue.

Every circuit but the test course comes in other weather and at other hours, for Quick Race and time trials too. They are
recipes (docs/MODDING.md "Course recipes" and "Night and day"): each is your own disc's course with another sky, light,
road and list of what glows after dark.

| Circuit | Day | Wet | Night | Wet night |
| --- | --- | --- | --- | --- |
| Trial Mountain, Deep Forest, Grand Valley, Midfield, Apricot Hill, Laguna Seca, Super Speedway, Rome, Seattle, Cote d'Azur, Tokyo R246 | the disc's | yes | yes | yes |
| Special Stage Route 5 | yes | the disc's (at night) | the disc's | the disc's |
| Special Stage Route 11 | yes | | the disc's | yes |
| Smokey Mountain North and South, Tahiti Circuit, Tahiti Maze | the disc's | | yes | |

The eleven of the first row also come "changeable": a GT Mode or Quick Race there may start in the dry and be caught by a
shower, or the other way round, and never the same way twice (docs/MODDING.md "Changing weather"). In the Beginner and
Amateur events every tire loses a little grip on the wet road. In Slicks or Wets? and the two endurance races dry tires
lose a lot of it, and the pits have wet ones ready.

The Beginner league's opponents drive some 4% quicker than GT3's own, in the disc's races and the mods' (docs/MODDING.md "How hard
a league is"). Take `events/league_pace.ini` away for GT3's own.

Every one of them has a race somewhere in GT Mode: `events/career_skies.ini` gives one round of twenty-three of GT3's own series
(never more) another hour or other weather, such as Formula GT's Tokyo R246 into the night or the American Championship's
Seattle in the rain. Take the file away to have them all as on the disc.

Fifteen of them also turn from day to night as you race ("day to night" after the name: the eleven of the first row and the
four rally tracks), over a race however long, or over twelve minutes in a time trial. "Midfield Raceway (round the clock)"
goes on into the morning.

The race tracks are lit by floodlights, the streets by their own lamps, windows and shops. The neon signs of Tokyo are drawn
for this mod with free typefaces (Dela Gothic One, Reggae One and Potta One, SIL Open Font License); the shops on them are
made up.

Elbows Out also uses the computer drivers' settings (docs/EVENT_RULES.md): its field brakes late, corners a little faster than
usual and leaves half the usual room.
