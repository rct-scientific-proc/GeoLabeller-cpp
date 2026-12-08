#include "view/snippet_keys.h"

namespace geolabeller::view {

namespace {

bool is_char(const KeyPress& press, char character) {
    return press.key == SnippetKey::Character && press.character == character;
}

// Would a number box do something with this key? A digit, or a key that
// edits or leaves the number.
bool edits_a_number(const KeyPress& press) {
    if (press.key == SnippetKey::Character) {
        return press.character >= '0' && press.character <= '9';
    }
    switch (press.key) {
        case SnippetKey::Minus: case SnippetKey::Plus:
        case SnippetKey::Period: case SnippetKey::Comma:
        case SnippetKey::Backspace: case SnippetKey::Delete:
        case SnippetKey::Left: case SnippetKey::Right:
        case SnippetKey::Up: case SnippetKey::Down:
        case SnippetKey::Home: case SnippetKey::End:
        case SnippetKey::PageUp: case SnippetKey::PageDown:
        case SnippetKey::Enter: case SnippetKey::Escape:
        case SnippetKey::Tab:
            return true;
        default:
            return false;
    }
}

bool altgr_typed(const KeyPress& press) {
    return press.ctrl && press.alt && press.typed_with_altgr &&
           (press.key == SnippetKey::LeftBracket ||
            press.key == SnippetKey::RightBracket);
}

KeyAction action(KeyAction::Kind kind) {
    KeyAction out;
    out.kind = kind;
    return out;
}

}  // namespace

KeyAction route_snippet_key(const KeyContext& context, const KeyPress& press) {
    using Kind = KeyAction::Kind;
    // A text field keeps every key it is given, its own Ctrl+Z included.
    if (context.focus == KeyFocus::Text) return action(Kind::None);
    // Ctrl+Z undoes; Ctrl+Y or Ctrl+Shift+Z redoes - in either view.
    if (is_char(press, 'Z') && press.ctrl && !press.shift && !press.alt) {
        return action(Kind::Undo);
    }
    if ((is_char(press, 'Y') && press.ctrl && !press.shift && !press.alt) ||
        (is_char(press, 'Z') && press.ctrl && press.shift && !press.alt)) {
        return action(Kind::Redo);
    }
    if (!context.single_view) {
        // The Grid: Ctrl+A picks the page; other chords are not its; a
        // plain key is the Grid's to take or leave.
        if (is_char(press, 'A') && press.ctrl && !press.shift && !press.alt) {
            return action(Kind::GridSelectAll);
        }
        if (press.ctrl || press.alt) return action(Kind::None);
        return action(Kind::GridKey);
    }
    // Ctrl+1-9: the class at that place in the list.
    if (press.ctrl && !press.shift && !press.alt &&
        press.key == SnippetKey::Character && press.character >= '1' &&
        press.character <= '9') {
        KeyAction out = action(Kind::ClassAt);
        out.index = press.character - '1';
        return out;
    }
    if (press.key == SnippetKey::Space) {
        KeyAction out = action(Kind::Step);
        out.delta = press.ctrl ? -1 : 1;
        return out;
    }
    if (is_char(press, 'J') && !press.ctrl && !press.alt) {
        return action(Kind::ShowOnMap);
    }
    // A number box keeps the keys that edit its number; a letter means
    // nothing to it, and is a section's or a tool's as anywhere else.
    if (context.focus == KeyFocus::Number && edits_a_number(press)) {
        return action(Kind::None);
    }
    // Sections answer to plain keys: Ctrl+A is not "accept", Ctrl+1 is not
    // a rating. [ and ] typed with AltGr are plain.
    if ((press.ctrl || press.alt) && !altgr_typed(press)) {
        return action(Kind::None);
    }
    // A tool's key picks it up - if its section is on.
    if (press.key == SnippetKey::Character &&
        context.tool_letters.find(press.character) != std::string::npos) {
        KeyAction out = action(Kind::Tool);
        out.letter = press.character;
        return out;
    }
    if (is_char(press, 'C')) {
        // The context window: not with a shape being clicked out.
        return action(context.polygon_open ? Kind::Swallowed : Kind::Context);
    }
    if (press.key == SnippetKey::Delete && press.repeat) {
        // Delete removes the label in hand; held down, the first press is
        // the one meant.
        return action(Kind::Swallowed);
    }
    return action(Kind::Sections);
}

}  // namespace geolabeller::view
