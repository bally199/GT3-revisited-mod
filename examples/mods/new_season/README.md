# New Season: twenty-two new GT Mode events

Copy this folder into the game's `mods` folder and the events appear in GT Mode's own league pages. Everything is in
the event files (see "Adding events" in [docs/MODDING.md](../../../docs/MODDING.md)) and the pictures are original.

| League | Event | Races | Cars on the grid |
| --- | --- | --- | --- |
| Beginner | Pocket Rocket Cup | 3 (championship) | 12 |
| Beginner | 32 Roadsters | 1 | 32 |
| Beginner | Midnight Touge | 3 (point to point) | 2 |
| Beginner | No Offers Refused | 4 (championship, 270 PS limit) | 16 |
| Amateur | Thunder Bowl | 1 | 24 |
| Amateur | Evo v Impreza: Grudge Match | 5 (championship) | 16 |
| Amateur | Expressway Club | 3 | 16 |
| Amateur | Ford v Chevy: Street | 4 (championship, 420 PS limit) | 16 |
| Amateur | Audi Sport quattro Cup | 5 (championship) | 16 |
| Amateur | Drivetrain Wars | 5 (championship, 280 PS limit) | 16 |
| Amateur | Boost v Breathing | 5 (championship, 300 PS limit) | 16 |
| Amateur | Day for Night | 3 (championship; the last one wet, at night) | 16 |
| Professional | Nocturne | 5 (championship, at night) | 16 |
| Amateur | Trial by Water | 2 (championship, wet, by day and by night) | 12 |
| Rally | World Rally All-Stars | 5 (championship) | 6 |
| Rally | Race to the Clouds | 2 (point to point) | 2 |
| Professional | Ford v Chevy: Track | 4 (championship) | 16 |
| Professional | Touring Car Masters | 5 (championship) | 16 |
| Professional | Clash of the Titans | 5 (championship) | 20 |
| Professional | 24 Minutes of Midfield | 1 (timed) | 32 |
| Professional | Monaco in the Rain | 1 (wet) | 16 |
| Professional | The Truly Annoying Race | 1 (200 PS limit) | 32 |

The power limits need a build with the `max_power` rule; an older one leaves them out. The last race asks for a build that makes
passing lines where a course has none (Complex String): on an older one its cars drive in one long queue.

Five courses with weather come with it, for Quick Race and time trials too: Deep Forest (rain), Trial Mountain (downpour),
Midfield (thunderstorm), Grand Valley (the storm) and Cote d'Azur (downpour). They are recipes (docs/MODDING.md "Course
recipes"): each is your own disc's course with the wet Route 5's sky and light.

Nine more are lit for another time of day (docs/MODDING.md "Night and day"): Tokyo R246 on a wet night, its neon and
street lamps on the road; Special Stage Routes 5 and 11 by day; and Trial Mountain, Grand Valley, Deep Forest, Apricot
Hill and the Côte d'Azur at night, under floodlights, with Trial Mountain in the rain too. The neon signs are drawn for this mod with free
typefaces (Dela Gothic One, Reggae One and Potta One, SIL Open Font License); the shops on them are made up.
