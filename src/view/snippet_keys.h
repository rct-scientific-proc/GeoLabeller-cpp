#pragma once

// Where a key pressed in the Snippet Editor goes - the Python app's
// SnippetEditor._take_key (app/snippet_editor/window.py), as a rule with
// no window: the window says what has the keyboard and which view is up,
// and does what this answers.
//
// The Python window claims every key aimed at it, in a fixed order, so
// that which keys work never depends on the last thing clicked: a text
// field keeps every key; Ctrl+Z and Ctrl+Y undo and redo in either view;
// the Grid has its own few; the Single view steps the list on Space,
// shows the snippet on the map on J, leaves a number box its digits,
// gives a class on Ctrl+1-9, a tool on its letter, the context window on
// C, and the rest to the sections in their order.

#include <string>

namespace geolabeller::view {

// A key, by what it is: a letter or digit by its character ('A'-'Z',
// '0'-'9'), the rest by name.
enum class SnippetKey {
    Other,
    Space, Escape, Enter, Backspace, Delete, Tab,
    Left, Right, Up, Down, Home, End, PageUp, PageDown,
    Minus, Plus, Period, Comma,
    LeftBracket, RightBracket,
    Character,          // a letter or a digit: see KeyPress::character
};

struct KeyPress {
    SnippetKey key = SnippetKey::Other;
    char character = 0;     // 'A'-'Z' or '0'-'9' for Character
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
    bool repeat = false;    // the key held down, repeating
    // Windows reports AltGr as Ctrl+Alt: [ and ] typed with it are those
    // characters, not chords.
    bool typed_with_altgr = false;
};

// What has the keyboard in the window.
enum class KeyFocus {
    Window,             // nothing that takes typing
    Text,               // a text field, or a class box being typed in
    Number,             // a number box
};

struct KeyContext {
    KeyFocus focus = KeyFocus::Window;
    bool single_view = true;            // else the Grid
    bool polygon_open = false;          // a shape being clicked out
    // The letter that picks up each tool, when its section is on (Move
    // label always): 'P' Paint, 'G' Polygon, 'D' Wand, 'O' Orient,
    // 'M' Measure, 'V' Move label.
    std::string tool_letters;
};

struct KeyAction {
    enum class Kind {
        None,               // not the editor's: the focused control's
        Undo,
        Redo,
        GridSelectAll,      // Ctrl+A in the Grid: the page picked
        GridKey,            // a plain key for the Grid (A, Escape...)
        ClassAt,            // Ctrl+1-9: the class at ``index`` (0-8)
        Step,               // Space: ``delta`` +1, Ctrl+Space -1
        ShowOnMap,          // J
        Tool,               // the tool of ``letter``
        Context,            // C: the context window on or off
        Swallowed,          // taken, and nothing done (a held Delete; C
                            // while a shape is being clicked out)
        Sections,           // for the sections on, in order
    };
    Kind kind = Kind::None;
    int index = 0;
    int delta = 0;
    char letter = 0;
};

KeyAction route_snippet_key(const KeyContext& context, const KeyPress& press);

}  // namespace geolabeller::view
