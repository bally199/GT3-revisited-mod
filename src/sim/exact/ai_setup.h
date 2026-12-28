#pragma once

// The AI course object's setup at race initialisation [ai §2]: 0x1F9B98 (before the cars are built, in the conductor's
// virtual 23) with the line loader 0x1F92F8, from our parse of the course file's AI line section (slot 31) and the course's
// road (CourseQuery): each control point's position, heading and radius converted from the file's fixed point, its road
// segment (from the file, or traced along the line by ground probes 0x1F8BA0 / 0x1F8BF8 / 0x1F91E8 when the file has none,
// which also marks each arc's turn direction in its kind byte), its race distance (0x18FA20) and the road's height, slope,
// bank and surface under it (0x1F8F40).

#include "formats/course/ai_lines.h"
#include "sim/exact/ai_course.h"
#include "sim/exact/course_query.h"
#include "sim/exact/program_data.h"

namespace gt3r::sim::exact {

// `lines` null: the course file has no AI line section (K +4 null; no lines). The program's line fallback table and loading
// order come from `d`.
AiCourse ai_course_setup(const CourseQuery& course, const course::AiLines* lines, const ProgramData& d);
// Ours: a course with a main line (6) and neither passing line (1 and 2: on the discs Complex String both ways, Tahiti Dirt's
// second course and most license layouts; Gran Turismo 4 Prologue's Citta di Aria and Grand Canyon) leaves its CPU cars no line
// to overtake on: they lift behind the car ahead [ai §8.2]. Makes both beside the main line, up to `offset` meters off it and
// closer where the road's edge is near. False when nothing was made.
bool add_passing_lines(AiCourse& k, const CourseQuery& course, float offset = 3.0f);
// 0x1F8EC8: the road's height under physics (x, y) for query height h from segment `seg` (the hint follows a hit), 0 off the
// road (miss set).
F road_height(const CourseQuery& course, s32& seg, bool& miss, F x, F y, F h);

} // namespace gt3r::sim::exact
