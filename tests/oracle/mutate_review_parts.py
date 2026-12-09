"""Mutation run for the Model Review side parts (Details, the reference
strip, Show on image, the description popup) and the grid counters they
follow: one change at a time, rebuild geolabeller_tests, run the parts'
and the grid's tests, put the file back byte for byte.

A mutation counts as caught only when the tests fail with it and pass
without it: run the tests unmutated first. From any checkout:

    python tests/oracle/mutate_review_parts.py            # every mutation
    python tests/oracle/mutate_review_parts.py D05 R*     # these; R* = every R

VCPKG_ROOT defaults to C:/vcpkg; the results go to
out/mutations/review_parts.json. Never run two at once in one checkout:
they share its build tree."""
import hashlib
import json
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]      # the checkout
EXE = ROOT / "out" / "build" / "bin" / "RelWithDebInfo" / "geolabeller_tests.exe"
FILTER = "[review_parts],[review_grid]"

DETAIL = "src/view/review_detail.cpp"
REF = "src/view/review_reference.cpp"
IMAGE = "src/view/review_image.cpp"
DESC = "src/view/review_description.cpp"
GRID = "src/view/review_grid.cpp"

M = [
    # -- Details ----------------------------------------------------------
    ("D01 frame_of truncates", DETAIL,
     "static_cast<int>(python_round_int(chip.pixel_x)) - size / 2,",
     "static_cast<int>(chip.pixel_x) - size / 2,"),
    ("D02 geometry max", DETAIL,
     "const double scale = std::min(", "const double scale = std::max("),
    ("D03 geometry top uses width", DETAIL,
     "(widget_h - shown_h) / 2.0, scale}", "(widget_h - shown_w) / 2.0, scale}"),
    ("D04 picture_point col <=", DETAIL,
     "col < picture_w", "col <= picture_w"),
    ("D05 picture_point 0 < row", DETAIL,
     "0 <= row", "0 < row"),
    ("D06 mark no half pixel", DETAIL,
     "const double x = g->left + (col + 0.5) * g->scale;",
     "const double x = g->left + col * g->scale;"),
    ("D07 mark right edge out", DETAIL,
     "x > right ||", "x >= right ||"),
    # Equivalent since 3.0.0: a widget of no size has no geometry, so the
    # rectangle a mark is drawn in always has some.
    ("D08 mark empty rect holds", DETAIL,
     "    if (g->left == right || g->top == bottom) return false;\n", ""),
    ("D09 splitlines CRLF one", DETAIL,
     "text[i + 1] == '\\n' ? 2 : 1", "text[i + 1] == '\\n' ? 1 : 1"),
    ("D10 splitlines no 0x1c", DETAIL,
     "c == 0x1c || ", ""),
    ("D11 splitlines no NEL", DETAIL,
     "        if (c == 0xc2 && i + 1 < text.size() && byte(i + 1) == 0x85) return 2;\n", ""),
    ("D12 splitlines empty tail", DETAIL,
     "if (start < text.size()) lines.push_back(text.substr(start));",
     "lines.push_back(text.substr(start));"),
    ("D13 escape >", DETAIL,
     'out += "&gt;";', 'out += ">";'),
    ("D14 ctor no clamp", DETAIL,
     ": context_(std::clamp(context, kDetailMinContext, kDetailMaxContext))",
     ": context_(context)"),
    ("D15 info joined by newline", DETAIL,
     'if (i) out += "<br>";', 'if (i) out += "\\n";'),
    ("D16 no Reading message", DETAIL,
     "if (reading_) return kDetailReading;", 'if (reading_) return "";'),
    ("D17 marks not frame-relative", DETAIL,
     "marks_.push_back({n.pixel_x - (*frame_)[0],", "marks_.push_back({n.pixel_x,"),
    ("D18 clear keeps button", DETAIL,
     "image_button_ = false;", "image_button_ = true;"),
    ("D19 clear keeps as-new shown", DETAIL,
     "    as_new_shown_ = false;\n", ""),
    ("D20 fresh chip not reading", DETAIL,
     "reading_ = true;", "reading_ = false;"),
    ("D21 fresh chip keeps measure", DETAIL,
     "        drop_measure();\n        measure_info_.clear();\n        frame_.reset();\n    }",
     "        measure_info_.clear();\n        frame_.reset();\n    }"),
    ("D22 lat 5 places", DETAIL,
     "python_fixed(at->lat, 6)", "python_fixed(at->lat, 5)"),
    ("D23 at 11 characters", DETAIL,
     "first_characters(earlier.at, 10)", "first_characters(earlier.at, 11)"),
    ("D24 no by", DETAIL,
     '        if (!earlier.by.empty()) standing += " by " + earlier.by;\n', ""),
    ("D25 source unbracketed", DETAIL,
     'standing += " (" + earlier.source + ")";', 'standing += " " + earlier.source;'),
    ("D26 no suggestion line", DETAIL,
     "if (suggestion != nullptr) {\n        lines.push_back(",
     "if (false) {\n        lines.push_back("),
    ("D27 moved one place", DETAIL,
     "python_fixed(chip.offset(), 0)", "python_fixed(chip.offset(), 1)"),
    ("D28 no rescaled line", DETAIL,
     "if (chip.rescaled) lines.push_back", "if (false) lines.push_back"),
    ("D29 near shows 3", DETAIL,
     "constexpr size_t kShown = 4;", "constexpr size_t kShown = 3;"),
    ("D30 near ignore clause gone", DETAIL,
     "} else if (chip.verdict == kIgnore) {", "} else if (false) {"),
    ("D31 near as-new inverted", DETAIL,
     "} else if (chip.as_new) {", "} else if (!chip.as_new) {"),
    ("D32 near reviewed clause", DETAIL,
     "if (chip.reviewed_before()) {\n            // Its own label",
     "if (false) {\n            // Its own label"),
    ("D33 description unescaped", DETAIL,
     "description_ += html_escape_text(parts[i]);", "description_ += parts[i];"),
    ("D34 description always shown", DETAIL,
     "description_shown_ = !chip.description.empty();", "description_shown_ = true;"),
    ("D35 hidden still reads", DETAIL,
     "    if (!shown_) return;        // hidden: nothing is read for the panel\n", ""),
    ("D36 read size default context", DETAIL,
     "chip_px * context_};", "chip_px * kDetailDefaultContext};"),
    ("D37 asked only when shown", DETAIL,
     "    asked_ = std::array<double, 2>{chip.pixel_x, chip.pixel_y};\n"
     "    if (!shown_) return;        // hidden: nothing is read for the panel\n",
     "    if (!shown_) return;        // hidden: nothing is read for the panel\n"
     "    asked_ = std::array<double, 2>{chip.pixel_x, chip.pixel_y};\n"),
    ("D38 pixels of another chip taken", DETAIL,
     "if (chip == nullptr || grid.detail_key() != key) return;",
     "if (chip == nullptr) return;"),
    ("D39 picture frame from chip size", DETAIL,
     "review_frame_of(*chip, std::max((*size)[0], (*size)[1]))",
     "review_frame_of(*chip, grid.options().chip_px * context_)"),
    ("D40 box top from x", DETAIL,
     "chip_frame[1] - frame[1],", "chip_frame[1] - frame[0],"),
    ("D41 centre y from x", DETAIL,
     "chip.pixel_y - frame[1]};", "chip.pixel_y - frame[0]};"),
    ("D42 new picture keeps measure", DETAIL,
     "    drop_measure();             // a new picture: the line meant the old one\n", ""),
    ("D43 failed keeps measure", DETAIL,
     "    failed_ = true;\n    drop_measure();\n", "    failed_ = true;\n"),
    ("D44 follow ignores refresh", DETAIL,
     "if (!key_ || *key_ != chip->key || refreshed) {", "if (!key_ || *key_ != chip->key) {"),
    ("D45 follow ignores rebuild", DETAIL,
     "read = read || rebuilt || resized ||", "read = read || resized ||"),
    ("D46 follow ignores resize", DETAIL,
     "read = read || rebuilt || resized ||", "read = read || rebuilt ||"),
    ("D47 follow ignores reloads", DETAIL,
     "std::find(reloaded.begin(), reloaded.end(), chip->key) != reloaded.end() ||",
     "false ||"),
    # The 3.0.0 fixes.
    ("D64 clear keeps the tick", DETAIL,
     "    as_new_checked_ = false;        // Python 3.0.0: stayed ticked\n", ""),
    ("D65 clear keeps moved", DETAIL,
     "    moved_ = false;                 // ...and kept the last chip's\n", ""),
    ("D66 failed keeps the marks", DETAIL,
     "    update_marks();             // Python 3.0.0: they stayed, on no picture\n", ""),
    ("D67 image name unescaped", DETAIL,
     'lines.push_back("<b>" + html_escape_text(chip.image_name) + "</b>  (" +',
     'lines.push_back("<b>" + chip.image_name + "</b>  (" +'),
    ("D68 called unescaped", DETAIL,
     "lines.push_back(html_escape_text(called(chip)));", "lines.push_back(called(chip));"),
    ("D69 standing unescaped", DETAIL,
     "lines.push_back(html_escape_text(standing));", "lines.push_back(standing);"),
    ("D70 near class unescaped", DETAIL,
     'line += html_escape_text(n.class_name) + " at ("', 'line += n.class_name + " at ("'),
    ("D71 suggestion unescaped", DETAIL,
     'lines.push_back("suggested: " + html_escape_text(suggestion->describe()));',
     'lines.push_back("suggested: " + suggestion->describe());'),
    ("D72 geometry at no size", DETAIL,
     "    if (!(scale > 0.0)) return std::nullopt;\n", ""),
    ("D48 follow ignores a moved centre", DETAIL,
     "!asked_ || (*asked_)[0] != chip->pixel_x || (*asked_)[1] != chip->pixel_y;",
     "!asked_;"),
    ("D49 follow never clears", DETAIL,
     "        if (key_) clear();\n", ""),
    ("D50 same context reads again", DETAIL,
     "    if (value == context_) return;\n    context_ = value;\n",
     "    context_ = value;\n"),
    ("D51 shown_again on an empty grid", DETAIL,
     "    if (grid.chips().empty()) return;\n    if (grid.detail_key() && !has_picture())",
     "    if (grid.detail_key() && !has_picture())"),
    ("D52 shown_again with a picture", DETAIL,
     "if (grid.detail_key() && !has_picture()) read_now(grid);",
     "if (grid.detail_key()) read_now(grid);"),
    ("D53 Measure off keeps the line", DETAIL,
     "    if (!on) {\n        drop_measure();\n        measure_info_.clear();",
     "    if (!on) {\n        measure_info_.clear();"),
    ("D54 measure text whole", DETAIL,
     'measure_text_ = text.substr(0, text.find(" ("));', "measure_text_ = text;"),
    ("D55 measure info bare", DETAIL,
     'measure_info_ = "Measured: " + text;', "measure_info_ = text;"),
    ("D56 right button ignored", DETAIL,
     "if (button == DetailButton::Right) {", "if (false) {"),
    ("D57 middle button measures", DETAIL,
     "    if (button != DetailButton::Left) return;\n", ""),
    ("D58 third point appends", DETAIL,
     "if (measure_.size() == 1) {\n        measure_.push_back(*point);",
     "if (measure_.size() >= 1) {\n        measure_.push_back(*point);"),
    ("D59 hover kept after second point", DETAIL,
     "measure_.push_back(*point);\n        hover_.reset();", "measure_.push_back(*point);"),
    ("D60 hover with no first point", DETAIL,
     "if (measuring_ && measure_.size() == 1) hover_", "if (measuring_) hover_"),
    ("D61 tick always changes", DETAIL,
     "    if (on == as_new_checked_) return false;\n", ""),
    ("D62 measure not frame-relative", DETAIL,
     "{px0 + measure_[0][0], py0 + measure_[0][1]}", "{measure_[0][0], py0 + measure_[0][1]}"),
    ("D63 measured with no frame", DETAIL,
     "if (measure_.size() != 2 || !frame_) {", "if (measure_.size() != 2) {"),
    # -- the reference strip ----------------------------------------------
    ("R01 key without class", REF,
     "python_round_int(e.pixel_y),\n            e.class_name};",
     "python_round_int(e.pixel_y),\n            std::string()};"),
    ("R02 key truncates", REF,
     "return {e.image_path, python_round_int(e.pixel_x),",
     "return {e.image_path, static_cast<std::int64_t>(e.pixel_x),"),
    ("R03 plural at 0", REF,
     '(n == 1 ? "" : "s")', '(n == 0 ? "" : "s")'),
    ("R04 floor_div truncates", REF,
     "return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;", "return q;"),
    ("R05 origin words", REF,
     'return "reviewed in an earlier round";', 'return "reviewed earlier";'),
    ("R06 ctor no clamp", REF,
     ": columns_(std::clamp(columns, 1, kReferenceMaxColumns))", ": columns_(columns)"),
    ("R07 no panel width", REF,
     "(panel_width ? panel_width : kReferenceFallbackWidth)", "kReferenceFallbackWidth"),
    ("R08 spacing per column", REF,
     "kReferenceSpacing * (columns_ - 1) - 2", "kReferenceSpacing * columns_ - 2"),
    ("R09 set_columns no clamp", REF,
     "    value = std::clamp(value, 1, kReferenceMaxColumns);\n    if (value == columns_) return false;\n",
     "    if (value == columns_) return false;\n"),
    ("R10 Ignore first", REF,
     "if (a_ignore != b_ignore) return !a_ignore;", "if (a_ignore != b_ignore) return a_ignore;"),
    ("R11 names reversed", REF,
     "return a.first < b.first;", "return a.first > b.first;"),
    ("R12 choice text raw name", REF,
     'learn_class_label(name) + " ("', 'name + " ("'),
    ("R13 choice not kept", REF,
     "    if (current) {\n        for (size_t i = 0;", "    if (false) {\n        for (size_t i = 0;"),
    ("R14 lost choice -1", REF,
     "std::max(found, 0);", "found;"),
    ("R15 same set takes the text bare", REF,
     "        count_ = !text.empty() ? text : (examples_.empty() ? kReferenceNoneYet : \"\");\n"
     "        return false;",
     "        count_ = text;\n        return false;"),
    ("R16 no none-yet text", REF,
     "(examples_.empty() ? kReferenceNoneYet : \"\");\n    return true;",
     "\"\";\n    return true;"),
    ("R17 dirty ignored", REF,
     "    if (!force && !dirty_) return;      // a cursor step gathers nothing\n", ""),
    ("R18 dirty not reset", REF,
     "    dirty_ = false;\n    static const Project none;", "    static const Project none;"),
    ("R19 rank reversed", REF,
     "if (ra != rb) return ra < rb;", "if (ra != rb) return ra > rb;"),
    ("R20 oldest first", REF,
     "return when_of(a) > when_of(b);", "return when_of(a) < when_of(b);"),
    ("R21 unstable sort", REF,
     "std::stable_sort(wanted.begin()", "std::sort(wanted.begin()"),
    ("R22 61 shown", REF,
     "std::min<size_t>(wanted.size(), kReferenceMaxShown)",
     "std::min<size_t>(wanted.size(), kReferenceMaxShown + 1)"),
    ("R23 earlier rounds pluralised", REF,
     'std::to_string(earlier) + " from earlier rounds"', 'plural(earlier, "earlier round")'),
    ("R24 no first-shown words", REF,
     "if (wanted.size() > shown.size()) {", "if (false) {"),
    ("R25 no verdict order", REF,
     "seq == grid.verdict_seq().end() ? 0 : seq->second;", "0;"),
    ("R26 when of every chip", REF,
     "        if (!chip.verdict) continue;\n", ""),
    ("R27 force does not read", REF,
     "if (set_examples(shown, text) || force) {", "if (set_examples(shown, text)) {"),
    ("R28 reads from the old set", REF,
     "const LearnExample& e = shown[i];", "const LearnExample& e = examples_[i];"),
    ("R29 stale pixels taken", REF,
     "if (generation != generation_ || !ok) return;", "if (!ok) return;"),
    ("R30 failed pixels taken", REF,
     "if (generation != generation_ || !ok) return;", "if (generation != generation_) return;"),
    ("R31 same choice refreshes", REF,
     "index >= static_cast<int>(choices_.size()) || index == index_) {",
     "index >= static_cast<int>(choices_.size())) {"),
    ("R32 shown not forced", REF,
     "if (on) refresh(grid, project, true);", "if (on) refresh(grid, project, false);"),
    ("R33 shown_again on an empty grid", REF,
     "    if (grid.chips().empty()) return;\n    if (pictures() <", "    if (pictures() <"),
    ("R34 shown_again always", REF,
     "if (pictures() < static_cast<int>(examples_.size())) refresh(grid, project, true);",
     "refresh(grid, project, true);"),
    ("R35 verdict changes ignored", REF,
     "    if (grid.verdict_changes() != seen_changes_) dirty_ = true;\n", ""),
    ("R36 resize not forced", REF,
     "if (rebuilt || resized) {", "if (rebuilt) {"),
    ("R37 rebuild not forced", REF,
     "if (rebuilt || resized) {", "if (resized) {"),
    ("R38 refresh ignored", REF,
     "} else if (refreshed) {", "} else if (false) {"),
    ("R39 hidden still gathers", REF,
     "    if (!shown_) return;\n    if (!force && !dirty_)", "    if (!force && !dirty_)"),
    ("R40 tile x one place", REF,
     "python_fixed(e.pixel_x, 0)", "python_fixed(e.pixel_x, 1)"),
    ("R41 same set keeps the count line", REF,
     "        count_ = !text.empty() ? text : (examples_.empty() ? kReferenceNoneYet : \"\");\n"
     "        return false;",
     "        if (!text.empty()) count_ = text;\n        return false;"),
    # -- Show on image ----------------------------------------------------
    ("I01 width not rescaled", IMAGE,
     ": static_cast<int>(python_round_int(picture.width * f));", ": picture.width;"),
    ("I02 box height from width", IMAGE,
     "frame.width / f, frame.height / f};", "frame.width / f, frame.width / f};"),
    ("I03 mark x unscaled", IMAGE,
     "out.mark = {chip.pixel_x / f,", "out.mark = {chip.pixel_x,"),
    ("I04 title colon", IMAGE,
     'title_ = std::string(kImageTitle) + " - " + name;',
     'title_ = std::string(kImageTitle) + ": " + name;'),
    ("I05 display ignored", IMAGE,
     "if (path_ && chip.image_path == *path_ && display_ && display == *display_) {",
     "if (path_ && chip.image_path == *path_) {"),
    ("I06 reading without name", IMAGE,
     'text_ = "Reading " + name + "...";', 'text_ = "Reading...";'),
    ("I07 box stays while reading", IMAGE,
     "    box_visible_ = false;\n    mark_visible_ = false;\n    text_ = \"Reading \"",
     "    mark_visible_ = false;\n    text_ = \"Reading \""),
    ("I08 kept hit not moved last", IMAGE,
     "        Kept entry = *kept;\n        kept_.erase(kept);\n        kept_.push_back(entry);\n",
     "        Kept entry = *kept;\n"),
    ("I09 kept hit still wanted", IMAGE,
     "        kept_.push_back(entry);\n        wanted_.reset();\n",
     "        kept_.push_back(entry);\n"),
    ("I10 kept by path only", IMAGE,
     "    wanted_ = path;\n    const auto kept = std::find_if(kept_.begin(), kept_.end(), [&](const Kept& k) {\n"
     "        return k.path == path && k.display == display;",
     "    wanted_ = path;\n    const auto kept = std::find_if(kept_.begin(), kept_.end(), [&](const Kept& k) {\n"
     "        return k.path == path;"),
    ("I11 update moves to end", IMAGE,
     "            kept->picture = *result;\n",
     "            kept_.erase(kept);\n            kept_.push_back({path, display, *result});\n"),
    ("I12 five kept", IMAGE,
     "while (kept_.size() > static_cast<size_t>(kImageKept))",
     "while (kept_.size() > static_cast<size_t>(kImageKept + 1))"),
    ("I13 newest dropped", IMAGE,
     "kept_.erase(kept_.begin());", "kept_.pop_back();"),
    ("I14 superseded read shown", IMAGE,
     "if (!wanted_ || path != *wanted_) return;", "if (!wanted_) return;"),
    ("I15 read of another image shown", IMAGE,
     "if (!chip_ || path != chip_->image_path) return;", "if (!chip_) return;"),
    ("I16 could-not-read full path", IMAGE,
     'text_ = "Could not read " + windows_file_name(path) + ".";',
     'text_ = "Could not read " + path + ".";'),
    ("I17 no fit", IMAGE,
     "    events_.push_back(ImageEvent::Fit);\n", ""),
    ("I18 no bring", IMAGE,
     "    if (bring) events_.push_back(ImageEvent::Bring);\n", ""),
    ("I19 empty standing joined", IMAGE,
     "if (!standing_.empty()) text_ += \"; \" + standing_;", "text_ += \"; \" + standing_;"),
    ("I20 mark never moved", IMAGE,
     "mark_moved_ = chip.moved();", "mark_moved_ = false;"),
    ("I21 refresh another image", IMAGE,
     "    if (!path_ || chip.image_path != *path_) return;\n    size_ = chip_px;",
     "    if (!path_) return;\n    size_ = chip_px;"),
    ("I22 follows while closed", IMAGE,
     "if (!visible_ || !chip_) return;", "if (!chip_) return;"),
    ("I23 chip not updated live", IMAGE,
     "    chip_ = *live;\n    if (refreshed", "    if (refreshed"),
    ("I24 reloads ignored", IMAGE,
     "if (refreshed || resized || !reloaded.empty())", "if (refreshed || resized)"),
    ("I25 resize ignored", IMAGE,
     "if (refreshed || resized || !reloaded.empty())", "if (refreshed || !reloaded.empty())"),
    ("I26 close keeps wanted", IMAGE,
     "    wanted_.reset();            // a read finishing now is not shown\n", ""),
    ("I27 text x two places", IMAGE,
     "python_fixed(chip.pixel_x, 1) +\n            \", \"", "python_fixed(chip.pixel_x, 2) +\n            \", \""),
    # -- the description popup --------------------------------------------
    ("P01 no spacing", DESC,
     "int taken = kDescriptionMargins[1] + kDescriptionMargins[3] + kDescriptionSpacing;",
     "int taken = kDescriptionMargins[1] + kDescriptionMargins[3];"),
    ("P02 heading not taken", DESC,
     "    if (heading_h) taken += *heading_h;\n", ""),
    ("P03 share 0.62", DESC,
     "static_cast<int>(screen_h * kDescriptionScreenShare)", "static_cast<int>(screen_h * 0.62)"),
    ("P04 whole needs room to spare", DESC,
     "if (height_of(text) <= budget) return text;", "if (height_of(text) < budget) return text;"),
    ("P05 cut needs room to spare", DESC,
     "if (height_of(cut(characters, middle)) <= budget) {",
     "if (height_of(cut(characters, middle)) < budget) {"),
    ("P06 no rstrip", DESC,
     "    while (!head.empty() && python_is_space(head.back())) head.pop_back();\n", ""),
    ("P07 left flip without offset", DESC,
     "x = where[0] - kDescriptionOffsetPx - size[0];", "x = where[0] - size[0];"),
    ("P08 right edge one past", DESC,
     "const int right = area[0] + area[2] - 1;", "const int right = area[0] + area[2];"),
    ("P09 left not clamped", DESC,
     "return {std::max(area[0], x), std::max(area[1], y)};", "return {x, std::max(area[1], y)};"),
    ("P10 heading always measured", DESC,
     "out.heading.empty() ? std::nullopt : std::optional<int>(heading_h)",
     "std::optional<int>(heading_h)"),
    ("P11 popup without description", DESC,
     " || chip->description.empty()) return std::nullopt;", ") return std::nullopt;"),
    ("P12 bottom flip on equal", DESC,
     "if (y + size[1] > bottom)", "if (y + size[1] >= bottom)"),
    # -- the grid's counters ----------------------------------------------
    ("G01 refreshes not counted", GRID,
     "    ++refreshes_;\n    const bool every_class", "    const bool every_class"),
    ("G02 set_classes verdicts", GRID,
     "    if (renamed || orphaned) ++verdict_changes_;\n", ""),
    ("G03 open verdicts", GRID,
     "    verdict_seq_.clear();\n    ++verdict_changes_;\n", "    verdict_seq_.clear();\n"),
    ("G04 refresh_earlier verdicts", GRID,
     "        fill_suggested_filter();\n    }\n    ++verdict_changes_;\n",
     "        fill_suggested_filter();\n    }\n"),
    ("G05 double_click verdicts", GRID,
     "    last_click_.reset();\n    ++verdict_changes_;\n", "    last_click_.reset();\n"),
    ("G06 give verdicts", GRID,
     "        verdict_seq_[chips[i]->key] = next_tick();\n    }\n    ++verdict_changes_;\n",
     "        verdict_seq_[chips[i]->key] = next_tick();\n    }\n"),
    ("G07 give_each verdicts", GRID,
     "        verdict_seq_[chip->key] = next_tick();\n    }\n    ++verdict_changes_;\n",
     "        verdict_seq_[chip->key] = next_tick();\n    }\n"),
    ("G08 restore verdicts", GRID,
     "            if (find_cell(chip->key) != nullptr) reload(*chip);\n        }\n    }\n    ++verdict_changes_;\n",
     "            if (find_cell(chip->key) != nullptr) reload(*chip);\n        }\n    }\n"),
    ("G09 clear_verdicts verdicts", GRID,
     "            reload(*chip);\n        }\n    }\n    ++verdict_changes_;\n",
     "            reload(*chip);\n        }\n    }\n"),
    # The 3.0.0 fixes.
    ("G10 set_classes counts every call", GRID,
     "if (renamed || orphaned) ++verdict_changes_;", "++verdict_changes_;"),
    ("G11 set_classes renames not counted", GRID,
     "if (renamed || orphaned) ++verdict_changes_;", "if (orphaned) ++verdict_changes_;"),
    ("G12 reserved name asked for", GRID,
     "    if (name == kReservedClass &&\n", "    if (false &&\n"),
    ("G13 reserved name refused unsaid", GRID,
     "        if (on_reserved_refused) on_reserved_refused();\n", ""),
    ("G14 reserved name refused though the project has it", GRID,
     "    if (name == kReservedClass &&\n"
     "        std::find(classes_.begin(), classes_.end(), name) == classes_.end()) {",
     "    if (name == kReservedClass) {"),
]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def build():
    env = dict(os.environ)
    env.setdefault("VCPKG_ROOT", "C:/vcpkg")
    r = subprocess.run(["cmake", "--build", "--preset", "dev", "--target", "geolabeller_tests"],
                       cwd=ROOT, env=env, capture_output=True, text=True)
    return r.returncode == 0, r.stdout[-3000:] + r.stderr[-2000:]


def run_tests():
    try:
        r = subprocess.run([str(EXE), FILTER], cwd=ROOT, capture_output=True, text=True,
                           timeout=600)
    except subprocess.TimeoutExpired:
        return False, "timeout"
    tail = "\n".join(r.stdout.splitlines()[-4:])
    return r.returncode == 0, tail


def main():
    only = set(sys.argv[1:])
    results = []
    for name, rel, old, new in M:
        ident = name.split()[0]
        if only and not any(ident == a or (a.endswith("*") and ident.startswith(a[:-1]))
                            for a in only):
            continue
        path = ROOT / rel
        original = path.read_bytes()
        text = original.decode("utf-8")
        if "\r\n" in text:
            # A file checked out with Windows line ends: the change's
            # lines end so too.
            old, new = old.replace("\n", "\r\n"), new.replace("\n", "\r\n")
        n = text.count(old)
        if n != 1:
            print(f"{name}: SKIPPED, the change is found {n} times", flush=True)
            results.append([name, "bad", n])
            continue
        path.write_bytes(text.replace(old, new).encode("utf-8"))
        t0 = time.time()
        try:
            ok, out = build()
            if not ok:
                print(f"{name}: BUILD FAILED\n{out}", flush=True)
                results.append([name, "build", ""])
                continue
            passed, tail = run_tests()
            verdict = "SURVIVED" if passed else "caught"
            print(f"{name}: {verdict} ({time.time() - t0:.0f} s)", flush=True)
            results.append([name, verdict, tail])
        finally:
            path.write_bytes(original)
            assert sha(path.read_bytes()) == sha(original)
    ok, out = build()
    print("rebuilt unmutated:", ok, flush=True)
    caught = sum(1 for r in results if r[1] == "caught")
    valid = sum(1 for r in results if r[1] in ("caught", "SURVIVED"))
    print(f"caught {caught}/{valid}", flush=True)
    for r in results:
        if r[1] != "caught":
            print("  ", r[0], r[1], flush=True)
    out = ROOT / "out" / "mutations"
    out.mkdir(parents=True, exist_ok=True)
    (out / "review_parts.json").write_text(json.dumps(results, indent=1))


if __name__ == "__main__":
    main()
