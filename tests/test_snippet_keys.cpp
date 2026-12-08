// Where a key goes in the Snippet Editor: SnippetEditor._take_key's order,
// rule by rule (app/snippet_editor/window.py).

#include <catch2/catch_test_macros.hpp>

#include "view/snippet_keys.h"

using namespace geolabeller::view;
using Kind = KeyAction::Kind;

namespace {

KeyPress letter(char c, bool ctrl = false, bool shift = false,
                bool alt = false) {
    KeyPress press;
    press.key = SnippetKey::Character;
    press.character = c;
    press.ctrl = ctrl;
    press.shift = shift;
    press.alt = alt;
    return press;
}

KeyPress named(SnippetKey key, bool ctrl = false, bool shift = false,
               bool alt = false) {
    KeyPress press;
    press.key = key;
    press.ctrl = ctrl;
    press.shift = shift;
    press.alt = alt;
    return press;
}

KeyContext single(std::string tools = "PGDOMV") {
    KeyContext context;
    context.tool_letters = std::move(tools);
    return context;
}

KeyContext grid() {
    KeyContext context;
    context.single_view = false;
    return context;
}

}  // namespace

TEST_CASE("A text field keeps every key, undo included", "[snippet_keys]") {
    KeyContext context = single();
    context.focus = KeyFocus::Text;
    for (const KeyPress& press :
         {letter('Z', true), letter('A'), named(SnippetKey::Space),
          letter('1', true), named(SnippetKey::Delete)}) {
        CHECK(route_snippet_key(context, press).kind == Kind::None);
    }
}

TEST_CASE("Undo and redo in either view, before anything else",
          "[snippet_keys]") {
    for (KeyContext context : {single(), grid()}) {
        context.focus = KeyFocus::Number;
        CHECK(route_snippet_key(context, letter('Z', true)).kind == Kind::Undo);
        CHECK(route_snippet_key(context, letter('Y', true)).kind == Kind::Redo);
        CHECK(route_snippet_key(context, letter('Z', true, true)).kind ==
              Kind::Redo);
        // Not with Alt, nor Ctrl+Shift+Y.
        CHECK(route_snippet_key(context, letter('Z', true, false, true)).kind !=
              Kind::Undo);
        CHECK(route_snippet_key(context, letter('Y', true, true)).kind !=
              Kind::Redo);
    }
}

TEST_CASE("The Grid's keys", "[snippet_keys]") {
    const KeyContext context = grid();
    CHECK(route_snippet_key(context, letter('A', true)).kind ==
          Kind::GridSelectAll);
    CHECK(route_snippet_key(context, letter('A', true, true)).kind == Kind::None);
    CHECK(route_snippet_key(context, letter('A')).kind == Kind::GridKey);
    CHECK(route_snippet_key(context, letter('A', false, true)).kind ==
          Kind::GridKey);
    CHECK(route_snippet_key(context, named(SnippetKey::Escape)).kind ==
          Kind::GridKey);
    CHECK(route_snippet_key(context, named(SnippetKey::Space)).kind ==
          Kind::GridKey);
    CHECK(route_snippet_key(context, letter('1', true)).kind == Kind::None);
    CHECK(route_snippet_key(context, letter('J', false, false, true)).kind ==
          Kind::None);
}

TEST_CASE("The Single view's keys, in their order", "[snippet_keys]") {
    const KeyContext context = single();
    // Ctrl+1-9: a class, by its place.
    const KeyAction klass = route_snippet_key(context, letter('3', true));
    CHECK(klass.kind == Kind::ClassAt);
    CHECK(klass.index == 2);
    CHECK(route_snippet_key(context, letter('0', true)).kind == Kind::None);
    CHECK(route_snippet_key(context, letter('3', true, true)).kind == Kind::None);
    // Space steps, Ctrl+Space back; whatever else is held.
    CHECK(route_snippet_key(context, named(SnippetKey::Space)).delta == 1);
    CHECK(route_snippet_key(context, named(SnippetKey::Space, true)).delta == -1);
    CHECK(route_snippet_key(context, named(SnippetKey::Space, false, true)).kind ==
          Kind::Step);
    // J: Show on Map, Shift or not; not as a chord.
    CHECK(route_snippet_key(context, letter('J')).kind == Kind::ShowOnMap);
    CHECK(route_snippet_key(context, letter('J', false, true)).kind ==
          Kind::ShowOnMap);
    CHECK(route_snippet_key(context, letter('J', true)).kind == Kind::None);
    // Tools by their letter, while their section is on.
    const KeyAction paint = route_snippet_key(context, letter('P'));
    CHECK(paint.kind == Kind::Tool);
    CHECK(paint.letter == 'P');
    CHECK(route_snippet_key(single("OV"), letter('P')).kind == Kind::Sections);
    CHECK(route_snippet_key(single("OV"), letter('V')).kind == Kind::Tool);
    // C: the context window - not while a shape is being clicked out.
    CHECK(route_snippet_key(context, letter('C')).kind == Kind::Context);
    KeyContext shaping = context;
    shaping.polygon_open = true;
    CHECK(route_snippet_key(shaping, letter('C')).kind == Kind::Swallowed);
    // A held Delete removes one label, not one a repeat.
    KeyPress held = named(SnippetKey::Delete);
    CHECK(route_snippet_key(context, held).kind == Kind::Sections);
    held.repeat = true;
    CHECK(route_snippet_key(context, held).kind == Kind::Swallowed);
    // The rest: the sections'. A chord is nobody's, but [ and ] typed
    // with AltGr are the characters.
    CHECK(route_snippet_key(context, letter('A')).kind == Kind::Sections);
    CHECK(route_snippet_key(context, letter('A', true)).kind == Kind::None);
    KeyPress bracket = named(SnippetKey::LeftBracket, true, false, true);
    CHECK(route_snippet_key(context, bracket).kind == Kind::None);
    bracket.typed_with_altgr = true;
    CHECK(route_snippet_key(context, bracket).kind == Kind::Sections);
}

TEST_CASE("A number box keeps what edits its number", "[snippet_keys]") {
    KeyContext context = single();
    context.focus = KeyFocus::Number;
    CHECK(route_snippet_key(context, letter('5')).kind == Kind::None);
    for (SnippetKey key : {SnippetKey::Minus, SnippetKey::Backspace,
                           SnippetKey::Delete, SnippetKey::Up, SnippetKey::Enter,
                           SnippetKey::Escape, SnippetKey::Tab}) {
        CHECK(route_snippet_key(context, named(key)).kind == Kind::None);
    }
    // Space, J and a letter are not the box's.
    CHECK(route_snippet_key(context, named(SnippetKey::Space)).kind == Kind::Step);
    CHECK(route_snippet_key(context, letter('J')).kind == Kind::ShowOnMap);
    CHECK(route_snippet_key(context, letter('P')).kind == Kind::Tool);
    CHECK(route_snippet_key(context, letter('A')).kind == Kind::Sections);
    // Ctrl+1-9 comes first.
    CHECK(route_snippet_key(context, letter('1', true)).kind == Kind::ClassAt);
}
