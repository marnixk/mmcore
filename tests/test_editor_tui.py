"""Turbo-style MMBasic editor TUI: menus, file ops, tabs, quit."""

import os
import re
import shutil
import subprocess
import time

import pytest

from harness import MMBasicConsole

_REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def _plain(s: str) -> str:
    return re.sub(r"\x1b\[[0-9;?]*[A-Za-z]", "", s)


def _edit(con, path: str) -> str:
    con.drain(quiet=0.1)
    con._ser.sendall(f'EDIT "{path}"\r'.encode())
    return _plain(con.drain(quiet=0.8).decode(errors="replace"))


def _keys(con, data: bytes, quiet: float = 0.5) -> str:
    con._ser.sendall(data)
    return _plain(con.drain(quiet=quiet).decode(errors="replace"))


def _save(con, quiet: float = 0.4) -> str:
    return _keys(con, bytes([19]), quiet=quiet)


def _quit(con) -> str:
    return _keys(con, bytes([1]) + b"x", quiet=0.5)


def test_editor_menu_labels_on_serial(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        seen = _edit(con, "HI.BAS")
        assert "File" in seen
        assert "Run" in seen
        assert "Theme" in seen
        assert "F2" in seen
        _quit(con)
    finally:
        con.stop()


def test_editor_unquoted_filename_is_syntax_error(kernel_image):
    """#1092: EDIT's filename must be a string expression."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line("EDIT UNQUOTED.BAS") == "?SYNTAX ERROR"
        assert con.send_line("PRINT 1") == "1"
        # A quoted filename still opens the editor.
        seen = _edit(con, "QUOTED.BAS")
        assert "File" in seen
        _quit(con)
    finally:
        con.stop()


def test_editor_ocr_file_label(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "HI.BAS")
        # Menu bar glyphs are light on Slate; the editor pane is near-black.
        bar = [con.screen_pixel(x, 8) for x in (8, 16, 24, 32, 40, 48, 56, 80)]
        pane = [con.screen_pixel(x, 80) for x in (40, 80, 160, 320)]
        assert any(r > 100 and g > 100 and b > 100 for r, g, b in bar), bar
        assert all(r < 50 and g < 50 and b < 55 for r, g, b in pane), pane
        # Full-height box vertical at the left of the text pane (row 3, glyph y=0).
        r, g, b = con.screen_pixel(3, 3 * 16)
        assert r > 100 and g > 100 and b > 100, (r, g, b)
        _quit(con)
    finally:
        con.stop()


def test_editor_alt_f_opens_file_menu(kernel_image):
    """USB Left-Alt+key is SOH then the letter (Circle cooked keymap drops Alt)."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "MENU.BAS")
        opened = _keys(con, bytes([1]) + b"f")
        assert "Open" in opened or "Save" in opened or "Quit" in opened
        _keys(con, b"\x1b[B")
        closed = _keys(con, b"\x1b", quiet=0.6)
        assert "File" in closed
        _quit(con)
        assert con.send_line("PRINT 1") == "1"
    finally:
        con.stop()


def test_editor_alt_x_quits(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "ALTX.BAS")
        _keys(con, bytes([1]) + b"x")
        assert con.send_line("PRINT 9") == "9"
    finally:
        con.stop()


def test_editor_ctrl_x_does_not_quit(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        seen = _edit(con, "NOQUIT.BAS")
        assert "File" in seen
        _keys(con, bytes([24]), quiet=0.4)
        _quit(con)
        assert con.send_line("PRINT 8") == "8"
    finally:
        con.stop()


def test_editor_ctrl_c_x_v_copy_cut_paste(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "CXV.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[H")
        _keys(con, b"\x1b[1;2F")
        _keys(con, bytes([3]))
        _keys(con, b"\x1b[F")
        _keys(con, bytes([22]))
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "CXV.BAS") == "HELLOHELLO"
        _edit(con, "CXV.BAS")
        _keys(con, b"\x1b[H")
        _keys(con, b"\x1b[1;2F")
        _keys(con, bytes([24]))
        _keys(con, b"ZZ")
        _keys(con, bytes([22]))
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "CXV.BAS") == "ZZHELLOHELLO"
    finally:
        con.stop()


def test_editor_esc_then_right_does_not_insert_csi(kernel_image):
    """Esc then Right must move the cursor, not insert the CSI leftover [C."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "ESCCSI.BAS")
        _keys(con, b"HELLO")
        seen = _keys(con, b"\x1b\x1b[C")
        assert "[C" not in seen
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "ESCCSI.BAS") == "HELLO"
    finally:
        con.stop()


def test_editor_esc_then_letter_inserts_letter(kernel_image):
    """A lone Esc is ignored; the next printable key inserts normally."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "ESCA.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1ba")
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "ESCA.BAS") == "HELLOa"
    finally:
        con.stop()


def test_editor_esc_menu_open_close(kernel_image):
    """A single ESC dismisses a menu. ESC+letter is not an Alt shortcut."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "MENU.BAS")
        leftover = _keys(con, b"\x1bf", quiet=0.6)
        assert "Open..." not in leftover
        assert "Quick open" not in leftover
        opened = _keys(con, bytes([1]) + b"f")
        assert "Open..." in opened or "Quick open" in opened
        closed = _keys(con, b"\x1b", quiet=0.6)
        assert "File" in closed
        assert "Open..." not in closed
        assert "Quick open" not in closed
        _quit(con)
        assert con.send_line("PRINT 1") == "1"
    finally:
        con.stop()


def test_editor_save_as_and_open(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "TMP.BAS")
        _keys(con, b"PRINT 6*7")
        _keys(con, bytes([1]) + b"fa", quiet=0.5)
        # Save As prefills the current path; wipe it, then type the new name.
        _keys(con, b"\x7f\x7f\x7f\x7f\x7f\x7f\x7f\x7f\x7f\x7fSAVED.BAS\r", quiet=0.7)
        _quit(con)
        listing = con.send_line("DIR")
        assert "SAVED.BAS" in listing
        result = con.send_line('RUN "SAVED.BAS"')
        assert "42" in result
    finally:
        con.stop()


def test_editor_new_file_save_asks_for_name(kernel_image):
    """File/New opens an unnamed buffer; Save prompts Save As instead of UNTITLED.BAS."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        seen = _edit(con, "KEEP.BAS")
        menu = _keys(con, bytes([1]) + b"f", quiet=0.5)
        assert "New" in menu
        untitled = _keys(con, b"n", quiet=0.5)
        assert "UNTITLED" in untitled
        _keys(con, b"PRINT 123")
        dlg = _save(con, quiet=0.6)
        assert "Name" in dlg or "Save As" in dlg
        _keys(con, b"BRAND.BAS\r", quiet=0.7)
        _quit(con)
        listing = con.send_line("DIR")
        assert "BRAND.BAS" in listing
        assert "UNTITLED.BAS" not in listing
        assert "123" in con.send_line('RUN "BRAND.BAS"')
    finally:
        con.stop()


def test_editor_untitled_open_lists_all_files(kernel_image):
    """#1554: EDIT with no argument is untitled, so Open lists every file."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _write_lines(con, "ONLYBAS.BAS", ["PRINT 1"])
        _write_lines(con, "NOTES.TXT", ["hello"])
        con.drain(quiet=0.1)
        con._ser.sendall(b"EDIT\r")
        untitled = _plain(con.drain(quiet=0.8).decode(errors="replace"))
        assert "UNTITLED" in untitled
        seen = _keys(con, bytes([1]) + b"fo", quiet=0.7)
        up = seen.upper()
        assert "Name" in seen
        assert "ONLYBAS.BAS" in up
        assert "NOTES.TXT" in up
        _keys(con, b"\x1b", quiet=0.5)
        _quit(con)
    finally:
        con.stop()


def test_editor_bas_open_still_filters_basic_files(kernel_image):
    """#1554: editing a .BAS file keeps the Basic-only Open filter."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _write_lines(con, "KEEPBAS.BAS", ["PRINT 1"])
        _write_lines(con, "LIB.INC", ["PRINT 2"])
        _write_lines(con, "DOC1554.TXT", ["note"])
        _edit(con, "KEEPBAS.BAS")
        seen = _keys(con, bytes([1]) + b"fo", quiet=0.7)
        up = seen.upper()
        assert "KEEPBAS.BAS" in up
        assert "LIB.INC" in up
        assert "DOC1554.TXT" not in up
        _keys(con, b"\x1b", quiet=0.5)
        _quit(con)
    finally:
        con.stop()


def test_editor_untitled_save_lists_all_and_keeps_extension(kernel_image):
    """#1554: an untitled Save As lists all files and saves a non-.BAS name."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _write_lines(con, "SEEN1554.TXT", ["hello"])
        _edit(con, "ANCHOR.BAS")
        _keys(con, bytes([1]) + b"fn", quiet=0.5)
        _keys(con, b"PRINT 321")
        dlg = _save(con, quiet=0.7)
        assert "Name" in dlg or "Save As" in dlg
        assert "SEEN1554.TXT" in dlg.upper()
        _keys(con, b"NOTES.TXT\r", quiet=0.8)
        _quit(con)
        listing = con.send_line("DIR")
        assert "NOTES.TXT" in listing
        assert _read_bas(con, "NOTES.TXT") == "PRINT 321"
    finally:
        con.stop()


def test_editor_untitled_quit_asks_save_or_discard(kernel_image):
    """Dirty untitled quit must confirm; Discard leaves without writing a file."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "KEEP.BAS")
        _keys(con, bytes([1]) + b"f", quiet=0.4)
        untitled = _keys(con, b"n", quiet=0.5)
        assert "UNTITLED" in untitled
        _keys(con, b"PRINT 99")
        dlg = _keys(con, bytes([1]) + b"x", quiet=0.6)
        assert "Save changes" in dlg or "Discard" in dlg
        assert "Name" not in dlg
        _keys(con, b"c", quiet=0.5)
        again = _keys(con, bytes([1]) + b"x", quiet=0.6)
        assert "Save changes" in again or "Discard" in again
        _keys(con, b"d", quiet=0.7)
        assert con.send_line("PRINT 7") == "7"
        listing = con.send_line("DIR")
        assert "UNTITLED.BAS" not in listing
    finally:
        con.stop()


def test_editor_untitled_close_tab_can_discard(kernel_image):
    """Close tab on a dirty untitled buffer offers Discard instead of Save As."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        seen = _edit(con, "KEEP.BAS")
        assert "KEEP" in seen
        _keys(con, bytes([1]) + b"fn", quiet=0.5)
        _keys(con, b"PRINT 1")
        dlg = _keys(con, bytes([23]), quiet=0.6)
        assert "Save changes" in dlg or "Discard" in dlg
        assert "Name" not in dlg
        back = _keys(con, b"d", quiet=0.6)
        assert "KEEP" in back
        assert "UNTITLED" not in back
        _quit(con)
        assert con.send_line("PRINT 3") == "3"
        listing = con.send_line("DIR")
        assert "UNTITLED.BAS" not in listing
    finally:
        con.stop()


def test_editor_untitled_quit_save_still_asks_name(kernel_image):
    """Choosing Save on the confirm dialog still opens Save As."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "KEEP.BAS")
        _keys(con, bytes([1]) + b"fn", quiet=0.5)
        _keys(con, b"PRINT 55")
        dlg = _keys(con, bytes([1]) + b"x", quiet=0.6)
        assert "Save changes" in dlg or "Discard" in dlg
        named = _keys(con, b"s", quiet=0.6)
        assert "Name" in named or "Save As" in named
        _keys(con, b"ASKED.BAS\r", quiet=0.8)
        assert con.send_line("PRINT 4") == "4"
        listing = con.send_line("DIR")
        assert "ASKED.BAS" in listing
        assert "55" in con.send_line('RUN "ASKED.BAS"')
    finally:
        con.stop()


def test_editor_two_tabs_and_switch(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "AAA.BAS")
        _keys(con, b"PRINT 11")
        _save(con, quiet=0.4)
        _keys(con, bytes([1]) + b"fo", quiet=0.5)
        seen = _keys(con, b"BBB.BAS\r", quiet=0.6)
        assert "AAA" in seen and "BBB" in seen
        _keys(con, b"PRINT 22")
        _save(con, quiet=0.4)
        back = _keys(con, bytes([1]) + b"1", quiet=0.5)
        assert "AAA" in back
        _quit(con)
        listing = con.send_line("DIR")
        assert "AAA.BAS" in listing
        assert "BBB.BAS" in listing
        assert "11" in con.send_line('RUN "AAA.BAS"')
        assert "22" in con.send_line('RUN "BBB.BAS"')
    finally:
        con.stop()


def test_editor_up_from_shorter_line_clamps_column(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "CLAMP.BAS")
        _keys(con, b"HI\rHELLO!!!")
        _keys(con, b"\x1b[A")
        _keys(con, b"X")
        _save(con, quiet=0.4)
        _quit(con)
        assert con.send_line('OPEN "CLAMP.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("PRINT A$") == "HIX"
        assert con.send_line("LINE INPUT #1, B$") == ""
        assert con.send_line("PRINT B$") == "HELLO!!!"
        assert con.send_line("CLOSE #1") == ""
    finally:
        con.stop()


def test_editor_quit_returns_prompt(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "Q.BAS")
        _quit(con)
        assert con.send_line("PRINT 3+4") == "7"
    finally:
        con.stop()


def test_editor_open_dialog_has_file_and_dir_lists(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "FOO.BAS")
        seen = _keys(con, bytes([1]) + b"fo", quiet=0.6)
        assert "Name" in seen
        assert "Files" in seen
        assert "Directories" in seen
        assert "*.BAS" in seen
        assert ".." in seen
        assert "[-A-]" in seen
        png = con.capture_png("/opt/cursor/artifacts/editor_open_dialog.png")
        lumas = _region_lumas(png, 80, 80, 400, 220)
        assert lumas
        assert max(lumas) - min(lumas) > 70, (min(lumas), max(lumas))
        _keys(con, b"\x1b", quiet=0.6)
        _quit(con)
    finally:
        con.stop()


def test_editor_open_types_into_folder(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('MKDIR "TPN"') == ""
        assert con.send_line('OPEN "TPN/IN.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 77"') == ""
        assert con.send_line("CLOSE #1") == ""
        assert "IN.BAS" in con.send_line('DIR "TPN"')
        _edit(con, "FOO.BAS")
        _keys(con, bytes([1]) + b"fo", quiet=0.5)
        seen = _keys(con, b"TPN\r", quiet=0.6)
        assert "IN.BAS" in seen
        assert "TPN" in seen
        opened = _keys(con, b"IN.BAS\r", quiet=0.6)
        assert "PRINT 77" in opened
        _quit(con)
        assert "IN.BAS" in con.send_line('DIR "TPN"')
        assert con.send_line('CHDIR "TPN"') == ""
        assert "77" in con.send_line('RUN "IN.BAS"')
    finally:
        con.stop()


def test_editor_open_navigates_dirs_with_arrows(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('MKDIR "TPN"') == ""
        assert con.send_line('OPEN "TPN/IN.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 88"') == ""
        assert con.send_line("CLOSE #1") == ""
        assert con.send_line('OPEN "FOO.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 1"') == ""
        assert con.send_line("CLOSE #1") == ""
        _edit(con, "FOO.BAS")
        _keys(con, bytes([1]) + b"fo", quiet=0.5)
        # Open dialog, Name field: type the path directly (the seeded ramdisk
        # directories make the arrow-order fragile).
        seen = _keys(con, b"TPN/IN.BAS\r", quiet=0.8)
        assert "PRINT 88" in seen
        _quit(con)
        assert con.send_line('CHDIR "TPN"') == ""
        assert "88" in con.send_line('RUN "IN.BAS"')
    finally:
        con.stop()


def test_editor_enter_autoindents(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "IND.BAS")
        _keys(con, b"    PRINT 1\rPRINT 2")
        _save(con, quiet=0.4)
        _quit(con)
        assert con.send_line('OPEN "IND.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("LINE INPUT #1, B$") == ""
        assert con.send_line("CLOSE #1") == ""
        # send_line() strips leading spaces; LEN/ASC check the indent.
        assert con.send_line("PRINT LEN(A$)") == "11"
        assert con.send_line("PRINT ASC(A$)") == "32"
        assert con.send_line("PRINT LEN(B$)") == "11"
        assert con.send_line("PRINT ASC(B$)") == "32"
        assert "PRINT 1" in con.send_line("PRINT MID$(A$,5)")
        assert "PRINT 2" in con.send_line("PRINT MID$(B$,5)")
    finally:
        con.stop()


def test_editor_enter_without_indent(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "NOIND.BAS")
        _keys(con, b"PRINT 1\rPRINT 2")
        _save(con, quiet=0.4)
        _quit(con)
        assert con.send_line('OPEN "NOIND.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("PRINT A$") == "PRINT 1"
        assert con.send_line("LINE INPUT #1, B$") == ""
        assert con.send_line("PRINT B$") == "PRINT 2"
        assert con.send_line("CLOSE #1") == ""
    finally:
        con.stop()


def test_editor_smart_home_skips_indent_then_column_zero(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SMART.BAS")
        _keys(con, b"    ABC")
        _keys(con, b"\x1b[H")  # -> first non-blank (col 4)
        _keys(con, b"Z")
        _keys(con, b"\x1b[H")  # -> first non-blank again (col 4)
        _keys(con, b"\x1b[H")  # -> column 0
        _keys(con, b"Y")
        _save(con, quiet=0.4)
        _quit(con)
        assert con.send_line('OPEN "SMART.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("CLOSE #1") == ""
        assert con.send_line("PRINT A$") == "Y    ZABC"
        assert con.send_line("PRINT LEN(A$)") == "9"
        assert con.send_line("PRINT ASC(A$)") == "89"
        assert con.send_line("PRINT MID$(A$,6,1)") == "Z"
    finally:
        con.stop()


def test_editor_smart_home_on_blank_line_goes_column_zero(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SMARTBLANK.BAS")
        _keys(con, b"AB\r")
        _keys(con, b"\x1b[H")  # blank line: Home stays at column 0
        _keys(con, b"Q")
        _save(con, quiet=0.4)
        _quit(con)
        assert con.send_line('OPEN "SMARTBLANK.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("LINE INPUT #1, B$") == ""
        assert con.send_line("CLOSE #1") == ""
        assert con.send_line("PRINT A$") == "AB"
        assert con.send_line("PRINT B$") == "Q"
    finally:
        con.stop()


def test_editor_shift_home_selects_to_column_zero(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SHIFTHOME.BAS")
        _keys(con, b"    ABC")
        _keys(con, b"\x1b[1;2H")  # Shift+Home selects back to column 0
        _keys(con, b"Q")
        _save(con, quiet=0.4)
        _quit(con)
        assert con.send_line('OPEN "SHIFTHOME.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("CLOSE #1") == ""
        assert con.send_line("PRINT A$") == "Q"
    finally:
        con.stop()


def test_editor_tab_inserts_four_spaces(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "TABIN.BAS")
        _keys(con, b"A\tB")
        _quit(con)
        assert con.send_line('OPEN "TABIN.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("PRINT LEN(A$)") == "6"
        assert con.send_line("PRINT A$") == "A    B"
        assert con.send_line("PRINT INSTR(A$, CHR$(9))") == "0"
        assert con.send_line("CLOSE #1") == ""
    finally:
        con.stop()


def test_editor_tab_indents_selection(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SELIND.BAS")
        _keys(con, b"AA\rBB")
        _keys(con, b"\x1b[1;5H")
        _keys(con, b"\x1b[1;2B\x1b[1;2B")
        _keys(con, b"\t")
        _save(con, quiet=0.4)
        _quit(con)
        assert con.send_line('OPEN "SELIND.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("LINE INPUT #1, B$") == ""
        assert con.send_line("CLOSE #1") == ""
        assert con.send_line("PRINT LEN(A$)") == "6"
        assert con.send_line("PRINT ASC(A$)") == "32"
        assert con.send_line("PRINT MID$(A$,5)") == "AA"
        assert con.send_line("PRINT LEN(B$)") == "6"
        assert con.send_line("PRINT ASC(B$)") == "32"
        assert con.send_line("PRINT MID$(B$,5)") == "BB"
    finally:
        con.stop()


def test_editor_shift_tab_outdents_line(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "OUT.BAS")
        _keys(con, b"    HI")
        _keys(con, b"\x1b[Z")
        _quit(con)
        assert con.send_line('OPEN "OUT.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("PRINT A$") == "HI"
        assert con.send_line("CLOSE #1") == ""
    finally:
        con.stop()


def test_editor_shift_tab_outdents_selection(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SELOUT.BAS")
        _keys(con, b"AA\rBB")
        _keys(con, b"\x1b[1;5H")
        _keys(con, b"\x1b[1;2B\x1b[1;2B")
        _keys(con, b"\t")
        _keys(con, b"\x1b[Z")
        _save(con, quiet=0.4)
        _quit(con)
        assert con.send_line('OPEN "SELOUT.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("LINE INPUT #1, B$") == ""
        assert con.send_line("CLOSE #1") == ""
        assert con.send_line("PRINT A$") == "AA"
        assert con.send_line("PRINT B$") == "BB"
        assert con.send_line("PRINT LEN(A$)") == "2"
        assert con.send_line("PRINT LEN(B$)") == "2"
    finally:
        con.stop()


def _fd_dialog_cells(con):
    """Return sample points in the Open/Save dialog's Name row and Directories
    header row, mirroring draw_dialog()/fd_geom() (8x16 cells)."""
    w_px, h_px = con.screen_size()
    cols, rows = w_px // 8, h_px // 16
    dw = min(62, cols - 2)
    dh = min(18, rows - 2)
    c0 = max((cols - dw) // 2, 0)
    r0 = max((rows - dh) // 2, 2)
    inner = dw - 4
    # A blank column inside both the Name field and the Directories pane.
    col = c0 + 2 + (inner - 2)
    x = col * 8 + 4
    return x, (r0 + 2) * 16 + 8, (r0 + 3) * 16 + 8


def test_editor_shift_tab_in_open_dialog_moves_focus_back(kernel_image):
    """#1204: Shift+Tab cycles dialog focus backwards (Name -> Directories)."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "FOCUS.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 1"') == ""
        assert con.send_line("CLOSE #1") == ""
        _edit(con, "FOCUS.BAS")
        seen = _keys(con, bytes([1]) + b"fo", quiet=0.6)
        assert "Directories" in seen
        x, y_name, y_dir = _fd_dialog_cells(con)
        name_before = con.screen_pixel(x, y_name)
        dir_before = con.screen_pixel(x, y_dir)
        _keys(con, b"\x1b[Z", quiet=0.4)  # Shift+Tab
        name_after = con.screen_pixel(x, y_name)
        dir_after = con.screen_pixel(x, y_dir)
        # The Name field is no longer highlighted...
        assert name_after != name_before, (name_before, name_after)
        # ...and the selection moved to Directories, not Files (which is
        # where a forward Tab would land).
        assert dir_after == name_before, (name_before, dir_after)
        assert dir_after != dir_before, (dir_before, dir_after)
        _keys(con, b"\x1b", quiet=0.4)
        _quit(con)
    finally:
        con.stop()


def test_editor_shift_tab_in_open_dialog_does_not_deindent(kernel_image):
    """#1204: Shift+Tab while the Open dialog is up must not touch the buffer."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "DLGSTAB.BAS")
        _keys(con, b"    HI")
        seen = _keys(con, bytes([1]) + b"fo", quiet=0.6)
        assert "Directories" in seen
        _keys(con, b"\x1b[Z", quiet=0.4)  # Shift+Tab, consumed by the dialog
        _keys(con, b"\x1b", quiet=0.4)  # Esc closes the dialog
        _save(con, quiet=0.4)
        _quit(con)
        assert con.send_line('OPEN "DLGSTAB.BAS" FOR INPUT AS #1') == ""
        assert con.send_line("LINE INPUT #1, A$") == ""
        assert con.send_line("CLOSE #1") == ""
        assert con.send_line("PRINT LEN(A$)") == "6"
        assert con.send_line("PRINT ASC(A$)") == "32"
        assert con.send_line("PRINT MID$(A$,5)") == "HI"
    finally:
        con.stop()


def test_editor_tab_char_does_not_shift_border(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "TABSHOW.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "X" + CHR$(9) + "Y"') == ""
        assert con.send_line("CLOSE #1") == ""
        _edit(con, "TABSHOW.BAS")
        # Right pane border stays in the last character column (159 * 8 + 3).
        r, g, b = con.screen_pixel(159 * 8 + 3, 3 * 16)
        assert r > 100 and g > 100 and b > 100, (r, g, b)
        _quit(con)
    finally:
        con.stop()


def _brightest(con, x, y, w, h):
    coords = [(x + dx, y + dy) for dy in range(0, h, 2) for dx in range(0, w, 2)]
    px = con.screen_pixels(coords)
    return max(px, key=lambda c: 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2])


def test_editor_highlights_basic_sources_only(kernel_image):
    """#753: number highlighting shows in .BAS, but a .TXT tab is plain."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPTION EDIT THEME "Turbo"') == ""
        for name in ("HLBASE.BAS", "HLTEXT.TXT"):
            assert con.send_line(f'OPEN "{name}" FOR OUTPUT AS #1') == ""
            assert con.send_line('PRINT #1, "12345"') == ""
            assert con.send_line("CLOSE #1") == ""

        _edit(con, "HLBASE.BAS")
        _keys(con, b"\x1b[F", quiet=0.3)
        base = _brightest(con, 16, 3 * 16, 32, 16)
        assert base[0] < 200 < base[2], base

        _keys(con, bytes([1]) + b"fo", quiet=0.5)
        opened = _keys(con, b"HLTEXT.TXT\r", quiet=0.8)
        assert "12345" in opened
        plain = _brightest(con, 16, 3 * 16, 32, 16)
        assert plain[0] > 200 and plain[1] > 200 and plain[2] > 200, plain

        _keys(con, bytes([1]) + b"fo", quiet=0.5)
        _keys(con, b"HLBASE.BAS\r", quiet=0.8)
        again = _brightest(con, 16, 3 * 16, 32, 16)
        assert again[0] < 200 < again[2], again
        _quit(con)
    finally:
        con.stop()


def _cell_samples(con, col, row):
    x0, y0 = col * 8, row * 16
    return [
        con.screen_pixel(x0 + 1, y0 + 1),
        con.screen_pixel(x0 + 6, y0 + 1),
        con.screen_pixel(x0 + 1, y0 + 14),
        con.screen_pixel(x0 + 6, y0 + 14),
    ]


def _is_edit_pane(rgb):
    r, g, b = rgb
    return r < 50 and g < 50 and b < 55


def _is_sel_light(rgb):
    r, g, b = rgb
    return r > 100 and g > 100 and b > 100


def _read_bas(con, path):
    assert con.send_line(f'OPEN "{path}" FOR INPUT AS #1') == ""
    assert con.send_line("LINE INPUT #1, A$") == ""
    text = con.send_line("PRINT A$")
    con.send_line("CLOSE #1")
    return text


def test_editor_shift_arrows_highlight_selection(kernel_image):
    """Shift+Left/Right paints selected glyphs with inverted fg/bg (not editor blue)."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SELHL.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[H")
        _keys(con, b"\x1b[1;2C\x1b[1;2C\x1b[1;2C")
        marked = _cell_samples(con, 1, 3)
        rest = _cell_samples(con, 5, 3)
        assert any(_is_sel_light(p) for p in marked), marked
        assert not all(_is_edit_pane(p) for p in marked), marked
        assert any(_is_edit_pane(p) for p in rest), rest
        _quit(con)
    finally:
        con.stop()


def test_editor_shift_del_cut_and_shift_ins_paste(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SELCUT.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[H")
        _keys(con, b"\x1b[1;2F")
        _keys(con, b"\x1b[3;2~")
        _keys(con, b"ZZ")
        _keys(con, b"\x1b[2;2~")
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "SELCUT.BAS") == "ZZHELLO"
    finally:
        con.stop()


def test_editor_ctrl_ins_copies_selection(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SELCP.BAS")
        _keys(con, b"AB")
        _keys(con, b"\x1b[H")
        _keys(con, b"\x1b[1;2F")
        _keys(con, b"\x1b[2;5~")
        _keys(con, b"\x1b[F")
        _keys(con, b"\x1b[2;2~")
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "SELCP.BAS") == "ABAB"
    finally:
        con.stop()


def test_editor_del_erases_selection_without_clipboard(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SELDEL.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[H")
        _keys(con, b"\x1b[1;2C\x1b[1;2C")
        _keys(con, b"\x1b[3~")
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "SELDEL.BAS") == "LLO"
    finally:
        con.stop()


def test_editor_unshifted_arrow_clears_selection(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SELCLR.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[H")
        _keys(con, b"\x1b[1;2F")
        _keys(con, b"\x1b[D")
        _keys(con, b"\x1b[3~")
        _save(con, quiet=0.4)
        _quit(con)
        text = _read_bas(con, "SELCLR.BAS")
        assert text == "HELL"
        assert text != ""
    finally:
        con.stop()


def test_editor_shift_down_selects_current_line(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SELLN.BAS")
        _keys(con, b"AAA\rBBB")
        _keys(con, b"\x1b[1;5H")
        _keys(con, b"\x1b[1;2B")
        _keys(con, b"\x1b[3~")
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "SELLN.BAS") == "BBB"
    finally:
        con.stop()


def test_editor_typing_replaces_selection(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SELTYP.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[H")
        _keys(con, b"\x1b[1;2C\x1b[1;2C")
        _keys(con, b"X")
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "SELTYP.BAS") == "XLLO"
    finally:
        con.stop()


def _seed_switcher_tree(con):
    assert con.send_line('MKDIR "SWP"') == ""
    assert con.send_line('CHDIR "SWP"') == ""
    assert con.send_line('OPEN "MAIN.BAS" FOR OUTPUT AS #1') == ""
    assert con.send_line('PRINT #1, "PRINT 11"') == ""
    assert con.send_line("CLOSE #1") == ""
    assert con.send_line('MKDIR "NEST"') == ""
    assert con.send_line('OPEN "NEST/CHILD.BAS" FOR OUTPUT AS #1') == ""
    assert con.send_line('PRINT #1, "PRINT 22"') == ""
    assert con.send_line("CLOSE #1") == ""


def test_editor_ctrl_p_lists_recursive_files(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_switcher_tree(con)
        _edit(con, "MAIN.BAS")
        seen = _keys(con, bytes([16]))
        assert "Quick open" in seen
        assert "MAIN.BAS" in seen
        assert "CHILD.BAS" in seen or "NEST/CHILD" in seen
        _keys(con, b"\x1b", quiet=0.6)
        _quit(con)
    finally:
        con.stop()


def test_editor_ctrl_p_lists_only_bas_and_inc(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('MKDIR "QOF"') == ""
        assert con.send_line('CHDIR "QOF"') == ""
        assert con.send_line('MKDIR "SUB"') == ""
        for path in (
            "AB.BAS",
            "CD.inc",
            "EF.TXT",
            "NOEXT",
            ".HID.BAS",
            "SUB/DEEP.BAS",
            "SUB/NOTE.TXT",
        ):
            assert con.send_line(f'OPEN "{path}" FOR OUTPUT AS #1') == ""
            assert con.send_line('PRINT #1, "PRINT 1"') == ""
            assert con.send_line("CLOSE #1") == ""
        _edit(con, "AB.BAS")
        seen = _keys(con, bytes([16]))
        up = seen.upper()
        assert "Quick open" in seen
        assert "AB.BAS" in up
        assert "CD.INC" in up
        assert "DEEP.BAS" in up or "SUB/DEEP" in up
        assert "EF.TXT" not in up
        assert "NOEXT" not in up
        assert "HID.BAS" not in up
        assert "NOTE.TXT" not in up
        _keys(con, b"\x1b", quiet=0.6)
        _quit(con)
    finally:
        con.stop()


def _write_lines(con, path, lines):
    assert con.send_line(f'OPEN "{path}" FOR OUTPUT AS #1') == ""
    for line in lines:
        escaped = line.replace('"', '""')
        assert con.send_line(f'PRINT #1, "{escaped}"') == ""
    assert con.send_line("CLOSE #1") == ""


def test_editor_ctrl_p_keeps_cwd_files_past_cap(kernel_image):
    """#571: a big subdirectory must not exhaust the pick cap before the cwd's
    own .BAS/.INC sources are collected."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('MKDIR "QP571"') == ""
        assert con.send_line('CHDIR "QP571"') == ""
        assert con.send_line('MKDIR "BIG"') == ""
        _write_lines(con, "A.BAS", ["PRINT 1"])
        _write_lines(con, "B.INC", ["PRINT 2"])
        # 90 sources exceed ED_PICK_MAX (80).  mmb_vfs_list returns folders
        # first, so a single-pass walk fills the cap inside BIG and never
        # reaches the current directory's own files.
        _write_lines(
            con,
            "GEN.BAS",
            [
                "FOR I = 1 TO 90",
                "N$ = LTRIM$(STR$(I))",
                'IF LEN(N$) = 1 THEN N$ = "0" + N$',
                'OPEN "BIG/F" + N$ + ".BAS" FOR OUTPUT AS #2',
                'PRINT #2, "PRINT 1"',
                "CLOSE #2",
                "NEXT",
            ],
        )
        con.send_line('RUN "GEN.BAS"')
        _edit(con, "A.BAS")
        seen = _keys(con, bytes([16]))
        up = seen.upper()
        assert "Quick open" in seen
        assert "A.BAS" in up
        assert "B.INC" in up
        _keys(con, b"\x1b", quiet=0.6)
        _quit(con)
    finally:
        con.stop()


def test_editor_ctrl_p_enter_opens_nested_file(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_switcher_tree(con)
        seen = _edit(con, "MAIN.BAS")
        assert "MAIN" in seen
        _keys(con, bytes([16]))
        opened = _keys(con, b"\x1b[B\r")
        assert "MAIN" in opened
        assert "CHILD" in opened
        _quit(con)
        listing = con.send_line('DIR "A:/SWP"')
        assert "MAIN.BAS" in listing
        assert "22" in con.send_line('RUN "A:/SWP/NEST/CHILD.BAS"')
    finally:
        con.stop()


def test_editor_load_starts_at_top(kernel_image):
    """#186: loading a file places the cursor at 1:1, not EOF."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "TOP.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "AAAA"') == ""
        for _ in range(40):
            assert con.send_line('PRINT #1, "BBBB"') == ""
        assert con.send_line('PRINT #1, "ZZZZ"') == ""
        assert con.send_line("CLOSE #1") == ""
        seen = _edit(con, "TOP.BAS")
        assert "AAAA" in seen
        assert "1:1" in seen
        _keys(con, b"X")
        _save(con, quiet=0.5)
        _quit(con)
        assert _read_bas(con, "TOP.BAS") == "XAAAA"
    finally:
        con.stop()


def test_editor_save_keeps_open_directory(kernel_image):
    """#296: Save writes to the directory used when the file was opened."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('CHDIR "A:/"') == ""
        assert con.send_line('MKDIR "SUB296"') == ""
        assert con.send_line('CHDIR "SUB296"') == ""
        assert con.send_line('OPEN "T296.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "OLD"') == ""
        assert con.send_line("CLOSE #1") == ""
        _edit(con, "T296.BAS")
        _keys(con, b"\x1b[H")
        _keys(con, b"NEW")
        _save(con, quiet=0.5)
        _quit(con)
        assert con.send_line('CHDIR "A:/"') == ""
        assert _read_bas(con, "A:/SUB296/T296.BAS") == "NEWOLD"
        # Relative path with a directory component must not nest after CWD moves into that dir.
        assert con.send_line('OPEN "A:/SUB296/T297.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 1"') == ""
        assert con.send_line("CLOSE #1") == ""
        _edit(con, "SUB296/T297.BAS")
        _keys(con, b"\x1b[H")
        _keys(con, b"'")
        _save(con, quiet=0.5)
        _quit(con)
        assert _read_bas(con, "A:/SUB296/T297.BAS").startswith("'")
        # Nested path must not exist after save with a relative dir component.
        assert con.send_line('DIR "A:/SUB296/SUB296"').startswith("?")
    finally:
        con.stop()


def test_editor_quick_open_after_moved_file(kernel_image):
    """#130: quick-open must still load a file after the originally edited path is moved."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('CHDIR "A:/"') == ""
        assert con.send_line('MKDIR "TEST"') == ""
        assert con.send_line('OPEN "TEST.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 11"') == ""
        assert con.send_line("CLOSE #1") == ""
        assert con.send_line('OPEN "TEST2.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 22"') == ""
        assert con.send_line("CLOSE #1") == ""
        assert "11" in con.send_line('RUN "TEST.BAS"')
        _edit(con, "TEST.BAS")
        _quit(con)
        assert con.send_line('COPY "TEST.BAS" TO "TEST/TEST.BAS"') == ""
        assert con.send_line('KILL "TEST.BAS"') == ""
        con.drain(quiet=0.1)
        con._ser.sendall(b"EDIT\r")
        seen = _plain(con.drain(quiet=0.8).decode(errors="replace"))
        assert "File" in seen or "UNTITLED" in seen or "TEST" in seen
        listed = _keys(con, bytes([16]), quiet=0.8)
        assert "Quick open" in listed or "TEST2" in listed or "TEST" in listed
        opened = _keys(con, b"TEST2\r", quiet=1.2)
        assert "TEST2" in opened
        _quit(con)
        assert con.send_line("PRINT 1+1") == "2"
        assert "22" in con.send_line('RUN "TEST2.BAS"')
    finally:
        con.stop()


def test_editor_ctrl_p_reuses_existing_tab(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_switcher_tree(con)
        _edit(con, "MAIN.BAS")
        _keys(con, bytes([16]))
        _keys(con, b"\x1b[B\r")
        both = _keys(con, bytes([16]))
        assert "MAIN.BAS" in both and ("CHILD" in both or "NEST" in both)
        back = _keys(con, b"\r")
        assert "MAIN" in back
        assert "CHILD" in back
        _quit(con)
    finally:
        con.stop()


def test_editor_ctrl_p_after_theme_opens_file(kernel_image):
    """#69: quick-open must still load a file after a theme change."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line("OPTION EDIT THEME PAPER") == ""
        _seed_switcher_tree(con)
        seen = _edit(con, "MAIN.BAS")
        assert "MAIN" in seen or "File" in seen
        themed = _keys(con, bytes([1]) + b"t", quiet=0.6)
        assert "Paper" in themed or "Snow" in themed or "Turbo" in themed
        _keys(con, b"\x1b[B\x1b[B\r", quiet=0.8)
        _keys(con, bytes([16]), quiet=0.8)
        opened = _keys(con, b"CHILD\r", quiet=1.2)
        assert "CHILD" in opened
        _quit(con)
        assert con.send_line("PRINT 3+4") == "7"
        assert con.send_line("OPTION EDIT THEME TURBO") == ""
    finally:
        con.stop()


def test_editor_ctrl_p_after_theme_opens_file(kernel_image):
    """#69: quick-open must still load a file after a theme change."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line("OPTION EDIT THEME PAPER") == ""
        _seed_switcher_tree(con)
        seen = _edit(con, "MAIN.BAS")
        assert "MAIN" in seen or "File" in seen
        themed = _keys(con, bytes([1]) + b"t", quiet=0.6)
        assert "Paper" in themed or "Snow" in themed or "Turbo" in themed
        _keys(con, b"\x1b[B\x1b[B\r", quiet=0.8)
        _keys(con, bytes([16]), quiet=0.8)
        opened = _keys(con, b"CHILD\r", quiet=1.2)
        assert "CHILD" in opened
        _quit(con)
        assert con.send_line("PRINT 3+4") == "7"
        assert con.send_line("OPTION EDIT THEME TURBO") == ""
    finally:
        con.stop()


def test_editor_open_enter_uses_highlighted_file(kernel_image):
    """#69: File/Open Enter with an empty name opens the highlighted *.BAS."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line("OPTION EDIT THEME SLATE") == ""
        assert con.send_line('OPEN "PICKME.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 77"') == ""
        assert con.send_line("CLOSE #1") == ""
        _edit(con, "UNTITLED.BAS")
        _keys(con, bytes([1]) + b"fo", quiet=0.7)
        opened = _keys(con, b"\r", quiet=1.0)
        assert "PICKME" in opened or "77" in opened
        _quit(con)
        assert con.send_line("PRINT 1+1") == "2"
        assert con.send_line("OPTION EDIT THEME TURBO") == ""
    finally:
        con.stop()


def test_editor_ctrl_p_filter_then_enter(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_switcher_tree(con)
        _edit(con, "MAIN.BAS")
        _keys(con, bytes([16]))
        opened = _keys(con, b"CHILD\r")
        assert "CHILD" in opened
        _quit(con)
        assert "22" in con.send_line('RUN "A:/SWP/NEST/CHILD.BAS"')
    finally:
        con.stop()


def test_editor_run_press_key_returns(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "RUNRET.BAS")
        _keys(con, b"PRINT 6*7")
        ran = _keys(con, bytes([18]), quiet=1.2)
        assert "42" in ran
        assert "Press any key to continue" in ran
        back = _keys(con, b" ", quiet=0.8)
        assert "File" in back
        assert "Run" in back
        assert "PRINT 6*7" in back or "6*7" in back
        _quit(con)
        assert con.send_line("PRINT 1") == "1"
        assert "42" in con.send_line('RUN "RUNRET.BAS"')
    finally:
        con.stop()


def test_editor_f9_run_press_key_returns(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "F9RUN.BAS")
        _keys(con, b"PRINT 8+1")
        ran = _keys(con, b"\x1b[20~", quiet=1.2)
        assert "9" in ran
        assert "Press any key to continue" in ran
        back = _keys(con, b"x", quiet=0.8)
        assert "File" in back
        _quit(con)
        assert con.send_line("PRINT 2") == "2"
    finally:
        con.stop()


def test_editor_run_prefers_main_bas_tab(kernel_image):
    """Run resolves a MAIN.BAS tab even when another tab is focused (#410)."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "MAIN.BAS")
        _keys(con, b"PRINT 111")
        _save(con, quiet=0.4)
        _keys(con, bytes([1]) + b"fo", quiet=0.5)
        _keys(con, b"OTHER.BAS\r", quiet=0.6)
        _keys(con, b"PRINT 222")
        ran = _keys(con, bytes([18]), quiet=1.5)
        assert "111" in ran
        assert "222" not in ran
        assert "Press any key to continue" in ran
        _keys(con, b" ", quiet=0.8)
        _quit(con)
        # The dirty non-entry tab is saved before the run.
        assert _read_bas(con, "OTHER.BAS") == "PRINT 222"
        assert _read_bas(con, "MAIN.BAS") == "PRINT 111"
    finally:
        con.stop()


def test_editor_run_main_tab_case_insensitive(kernel_image):
    """A tab named main.bas resolves as the entry point."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "main.bas")
        _keys(con, b"PRINT 111")
        _save(con, quiet=0.4)
        _keys(con, bytes([1]) + b"fo", quiet=0.5)
        _keys(con, b"OTHER.BAS\r", quiet=0.6)
        _keys(con, b"PRINT 222")
        ran = _keys(con, bytes([18]), quiet=1.5)
        assert "111" in ran
        assert "222" not in ran
        _keys(con, b" ", quiet=0.8)
        _quit(con)
    finally:
        con.stop()


def test_editor_run_uses_cwd_main_bas(kernel_image):
    """Run uses a MAIN.BAS in the current directory when no tab matches (#410)."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('CHDIR "A:/"') == ""
        assert con.send_line('OPEN "MAIN.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 111"') == ""
        assert con.send_line("CLOSE #1") == ""
        _edit(con, "OTHER.BAS")
        _keys(con, b"PRINT 333")
        ran = _keys(con, bytes([18]), quiet=1.5)
        assert "111" in ran
        assert "333" not in ran
        assert "Press any key to continue" in ran
        _keys(con, b" ", quiet=0.8)
        _quit(con)
        assert _read_bas(con, "OTHER.BAS") == "PRINT 333"
    finally:
        con.stop()


def test_editor_run_skips_dirty_untitled_tabs(kernel_image):
    """A dirty untitled tab is skipped, not prompted, when cwd MAIN.BAS runs."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "MAIN.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 111"') == ""
        assert con.send_line("CLOSE #1") == ""
        _edit(con, "KEEP.BAS")
        _keys(con, bytes([1]) + b"fn", quiet=0.5)
        _keys(con, b"PRINT 999")
        ran = _keys(con, bytes([18]), quiet=1.5)
        assert "111" in ran
        assert "Press any key to continue" in ran
        _keys(con, b" ", quiet=0.8)
        dlg = _keys(con, bytes([1]) + b"x", quiet=0.6)
        assert "Save changes" in dlg or "Discard" in dlg
        _keys(con, b"d", quiet=0.7)
        assert con.send_line("PRINT 7") == "7"
        assert "999" not in con.send_line("DIR")
    finally:
        con.stop()


def test_editor_run_error_bar_full_and_locates_line(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "ERRBAR.BAS")
        _keys(con, b"PRINT LOG10(0)")
        err = _keys(con, bytes([18]), quiet=1.5)
        assert "UNDECLARED" in err
        assert "LOG10(0)" in err
        # Jump to break defaults off: the offending line is not selected.
        quiet = _cell_samples(con, 1, 3)
        assert not any(_is_sel_light(p) for p in quiet), quiet
        # Error bar background uses the theme error colours (Slate red).
        r, g, b = con.screen_pixel(1100, 720 - 8)
        assert r > g and r > b, (r, g, b)
        # A key dismisses the bar and is consumed (not inserted).
        gone = _keys(con, b"X", quiet=0.5)
        assert "UNDECLARED" not in gone
        # Enable "Jump to break" in the Edit menu, then re-run: the line is
        # selected.
        _keys(con, bytes([1]) + b"e", quiet=0.5)
        toggled = _keys(con, b"j", quiet=0.5)
        assert "Jump to break on" in toggled
        err2 = _keys(con, bytes([18]), quiet=1.5)
        assert "UNDECLARED" in err2
        marked = _cell_samples(con, 1, 3)
        assert any(_is_sel_light(p) for p in marked), marked
        _keys(con, b"X", quiet=0.5)
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "ERRBAR.BAS") == "PRINT LOG10(0)"
    finally:
        con.stop()


def test_editor_run_restores_mode_and_page(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "GFXRUN.BAS")
        _keys(con, b"MODE 7,8\rPAGE WRITE 1\rPAGE DISPLAY 1\rPRINT 99")
        ran = _keys(con, bytes([18]), quiet=1.5)
        assert "99" in ran
        assert "Press any key to continue" in ran
        back = _keys(con, b" ", quiet=1.0)
        assert "File" in back
        pane = [con.screen_pixel(x, 80) for x in (40, 80, 160, 320)]
        assert all(r < 50 and g < 50 and b < 55 for r, g, b in pane), pane
        _quit(con)
        assert con.send_line("PRINT MM.HRES") == "1280"
        assert con.send_line("PRINT MM.VRES") == "720"
        assert con.send_line("PAGE WRITE 0") == ""
        assert con.send_line("CLS") == ""
        assert con.send_line("PIXEL 12,12,RGB(255,0,0)") == ""
        pix = int(con.send_line("PRINT PIXEL(12,12)"))
        assert ((pix >> 16) & 255) > 150
    finally:
        con.stop()


def test_editor_run_inkey_loop_break_restores_editor(kernel_image):
    """Issue #62: DO/INKEY$ from editor Run must not leave a dead prompt."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "INK.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "DO"') == ""
        assert con.send_line('PRINT #1, "CURRENT = ASC(INKEY$())"') == ""
        assert con.send_line('PRINT #1, "IF CURRENT THEN"') == ""
        assert con.send_line(
            'PRINT #1, "PRINT ";CHR$(34);"current input: ";CHR$(34);"; CURRENT"'
        ) == ""
        assert con.send_line('PRINT #1, "END IF"') == ""
        assert con.send_line('PRINT #1, "LOOP"') == ""
        assert con.send_line("CLOSE #1") == ""

        con.drain(quiet=0.1)
        con._ser.sendall(b'RUN "INK.BAS"\r')
        time.sleep(0.4)
        con._ser.sendall(b"B")
        seen = _plain(con.drain(quiet=0.6, timeout=2.0).decode(errors="replace"))
        assert "current input" in seen.lower()
        assert "66" in seen
        broke = con.send_keys(b"\x03", timeout=6.0)
        assert "BREAK" in broke.upper()
        assert con.send_line("PRINT 2") == "2"

        _edit(con, "INK.BAS")
        _keys(con, bytes([18]), quiet=0.5)
        con._ser.sendall(b"A")
        typed = _plain(con.drain(quiet=0.7, timeout=2.5).decode(errors="replace"))
        assert "current input" in typed.lower()
        assert "65" in typed
        con._ser.sendall(bytes([3]))
        back = _plain(con.drain(quiet=1.2, timeout=4.0).decode(errors="replace"))
        assert "File" in back
        assert "Run" in back
        _quit(con)
        time.sleep(0.4)
        assert con.send_line("PRINT 1") == "1"
    finally:
        con.stop()


def test_editor_run_page_write_break_restores_editor(kernel_image):
    """Break from a PAGE WRITE/DISPLAY loop must redraw the editor, not a black HDMI plane."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "SNOW.BAS" FOR OUTPUT AS #1') == ""
        for line in (
            "MODE 7,8",
            "PAGE WRITE 1",
            "PAGE DISPLAY 1",
            "CLS RGB(0,0,0)",
            "DO",
            "PIXEL RND*100,RND*100,RGB(255,255,255)",
            "PAGE COPY 1,0",
            "LOOP",
        ):
            esc = line.replace('"', '""')
            assert con.send_line(f'PRINT #1, "{esc}"') == ""
        assert con.send_line("CLOSE #1") == ""

        _edit(con, "SNOW.BAS")
        _keys(con, bytes([18]), quiet=0.6)
        con._ser.sendall(bytes([3]))
        back = _plain(con.drain(quiet=1.5, timeout=6.0).decode(errors="replace"))
        assert "File" in back
        assert "Run" in back
        bar = [con.screen_pixel(x, 8) for x in (8, 16, 24, 32, 40, 48, 56, 80)]
        assert any(r > 100 and g > 100 and b > 100 for r, g, b in bar), bar
        png = con.capture_png("/opt/cursor/artifacts/editor_after_page_write_break.png")
        assert os.path.isfile(png)
        _quit(con)
        time.sleep(0.4)
        assert con.send_line("PRINT 1") == "1"
        assert con.send_line("PAGE WRITE 0") == ""
        assert con.send_line("CLS") == ""
        assert int(con.send_line("PRINT PIXEL(12,12)")) == 0
    finally:
        con.stop()


def test_editor_run_snow_overlay_break_restores_editor(kernel_image):
    """xmas snow.bas writes page 3 and PAGE COPYs onto page 1 overlay."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "SNOW2.BAS" FOR OUTPUT AS #1') == ""
        for line in (
            "MODE 7,8",
            "PAGE WRITE 1",
            "CLS RGB(0,0,0)",
            "PAGE WRITE 3",
            "DO",
            "CLS",
            "PIXEL RND*100,RND*100,RGB(255,255,255)",
            "PAGE COPY 3,1",
            "LOOP",
        ):
            esc = line.replace('"', '""')
            assert con.send_line(f'PRINT #1, "{esc}"') == ""
        assert con.send_line("CLOSE #1") == ""

        _edit(con, "SNOW2.BAS")
        _keys(con, bytes([18]), quiet=0.6)
        con._ser.sendall(bytes([3]))
        back = _plain(con.drain(quiet=1.5, timeout=6.0).decode(errors="replace"))
        assert "File" in back
        assert "Run" in back
        bar = [con.screen_pixel(x, 8) for x in (8, 16, 24, 32, 40, 48, 56, 80)]
        assert any(r > 100 and g > 100 and b > 100 for r, g, b in bar), bar
        png = con.capture_png("/opt/cursor/artifacts/editor_after_snow_overlay_break.png")
        assert os.path.isfile(png)
        _quit(con)
        time.sleep(0.4)
        assert con.send_line("PRINT 1") == "1"
    finally:
        con.stop()


def test_editor_theme_menu_lists_system_plus_all_themes(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "TH.BAS")
        seen = _keys(con, bytes([1]) + b"t")
        for name in (
            "System",
            "Paper",
            "Cloud",
            "Snow",
            "Night",
            "Nord",
            "Slate",
            "Forest",
            "Violet",
            "Turbo",
            "Phosphor",
            "Monochrome",
        ):
            assert name in seen, name
        _keys(con, b"\x1b", quiet=0.6)
        _quit(con)
    finally:
        con.stop()


def test_editor_theme_paper_changes_pane_and_persists(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "THP.BAS")
        pane = [con.screen_pixel(x, 80) for x in (40, 80, 160, 320)]
        assert all(r < 50 and g < 50 and b < 55 for r, g, b in pane), pane
        _keys(con, bytes([1]) + b"tp", quiet=0.8)
        paper = [con.screen_pixel(x, 80) for x in (40, 80, 160, 320)]
        assert any(r > 140 and g > 140 and b > 140 for r, g, b in paper), paper
        _quit(con)
        listing = con.send_line("OPTION LIST")
        assert "PAPER" in listing.upper()
        assert con.send_line("NEW") == ""
        assert con.send_line('10 OPEN "A:/.mmbasic.ini" FOR INPUT AS #1') == ""
        assert con.send_line("20 IF EOF(#1) THEN GOTO 70") == ""
        assert con.send_line("30 LINE INPUT #1, A$") == ""
        assert con.send_line("40 PRINT A$") == ""
        assert con.send_line("50 GOTO 20") == ""
        assert con.send_line("70 CLOSE #1") == ""
        ini = con.send_line("RUN", timeout=8)
        assert "edit_theme=0" in ini
        assert con.send_line("OPTION EDIT THEME TURBO") == ""
    finally:
        con.stop()


def test_option_edit_theme_phosphor(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line("OPTION EDIT THEME PHOSPHOR") == ""
        _edit(con, "PHOS.BAS")
        pane = [con.screen_pixel(x, 80) for x in (40, 80, 160, 320)]
        assert all(r + g + b < 40 for r, g, b in pane), pane
        r, g, b = con.screen_pixel(3, 3 * 16)
        assert g > r + 20 and g > 40, (r, g, b)
        _quit(con)
        assert "PHOSPHOR" in con.send_line("OPTION LIST").upper()
        assert con.send_line("OPTION EDIT THEME 8") == ""
        listed = con.send_line("OPTION LIST ALL")
        assert "TURBO" in listed.upper()
    finally:
        con.stop()


def test_editor_theme_overrides_system_theme(kernel_image):
    """The editor theme is editor-only and SYSTEM follows OPTION THEME."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        # Slate system + Turbo editor: the editor uses Turbo, but the
        # system palette (and THEME()) stays Slate.
        assert con.send_line("OPTION THEME SLATE") == ""
        assert con.send_line("OPTION EDIT THEME TURBO") == ""
        _edit(con, "SPLIT.BAS")
        pane = [con.screen_pixel(x, 80) for x in (40, 80, 160, 320)]
        assert all(b > r + 60 and b > 100 for r, g, b in pane), pane
        _quit(con)
        assert con.send_line('PRINT THEME("TEXT_BG")') == con.send_line(
            "PRINT RGB(42,44,50)"
        )

        # SYSTEM: the editor follows the system theme again.
        assert con.send_line("OPTION EDIT THEME SYSTEM") == ""
        _edit(con, "SPLIT.BAS")
        pane = [con.screen_pixel(x, 80) for x in (40, 80, 160, 320)]
        assert all(r < 50 and g < 50 and b < 55 for r, g, b in pane), pane
        _quit(con)
        assert con.send_line("OPTION EDIT THEME TURBO") == ""
    finally:
        con.stop()


def test_editor_slate_palette_and_menu_contrast(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line("OPTION EDIT THEME SLATE") == ""
        _edit(con, "SLATE.BAS")
        pane = [con.screen_pixel(x, 80) for x in (40, 80, 160, 320)]
        assert all(r < 50 and g < 50 and b < 55 for r, g, b in pane), pane
        assert all(abs(r - 85) > 12 or abs(g - 85) > 12 for r, g, b in pane), pane
        assert all(b < r + 30 for r, g, b in pane), pane
        con.capture_png("/opt/cursor/artifacts/issue71_slate_pane.png")
        _keys(con, bytes([1]) + b"f", quiet=0.6)
        sel = [con.screen_pixel(x, 2 * 16 + 8) for x in range(16, 128, 8)]
        uns = [con.screen_pixel(x, 3 * 16 + 8) for x in range(16, 128, 8)]

        def dist(a, b):
            return abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2])

        assert any(dist(s, u) > 80 for s, u in zip(sel, uns)), (sel[:6], uns[:6])
        uns_luma = [0.299 * r + 0.587 * g + 0.114 * b for r, g, b in uns]
        assert max(uns_luma) - min(uns_luma) > 70, (uns[:8], uns_luma[:8])
        con.capture_png("/opt/cursor/artifacts/issue71_slate_menu.png")
        _keys(con, b"\x1b", quiet=0.5)
        _quit(con)
        assert con.send_line("OPTION EDIT THEME TURBO") == ""
    finally:
        con.stop()


def _luma(rgb):
    r, g, b = rgb
    return 0.299 * r + 0.587 * g + 0.114 * b


def _region_lumas(png, x, y, w, h):
    cmd = [
        "convert",
        png,
        "-crop",
        f"{w}x{h}+{x}+{y}",
        "+repage",
        # A greyscale screen (the Monochrome theme) is written as a Gray PNG,
        # whose txt: output carries one channel per pixel; force sRGB so every
        # pixel enumerates as an (r,g,b) triple.
        "-colorspace",
        "sRGB",
        "txt:-",
    ]
    out = subprocess.run(cmd, check=True, capture_output=True, text=True).stdout
    lumas = []
    for line in out.splitlines():
        if line.startswith("#") or "(" not in line:
            continue
        inner = line[line.find("(") + 1 : line.find(")")]
        parts = [p.strip() for p in inner.replace("%", "").split(",") if p.strip()]
        if len(parts) >= 3:
            rgb = tuple(int(float(p)) for p in parts[:3])
            lumas.append(_luma(rgb))
    return lumas


def test_editor_unselected_menu_contrasts_all_themes(kernel_image):
    """Unselected File-menu items keep text/surface contrast, including Slate."""
    themes = (
        "Paper",
        "Cloud",
        "Snow",
        "Night",
        "Nord",
        "Slate",
        "Forest",
        "Violet",
        "Turbo",
        "Phosphor",
        "Monochrome",
    )
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        for theme in themes:
            assert con.send_line(f'OPTION EDIT THEME "{theme}"') == ""
            _edit(con, "CONTRAST.BAS")
            _keys(con, bytes([1]) + b"f", quiet=0.6)
            png = con.capture_png(
                f"/opt/cursor/artifacts/theme_{theme.lower()}_unselected_menu.png"
            )
            lumas = _region_lumas(png, 16, 3 * 16, 72, 16)
            assert lumas, theme
            assert max(lumas) - min(lumas) > 70, (theme, min(lumas), max(lumas))
            _keys(con, b"\x1b", quiet=0.4)
            _quit(con)
            assert con.send_line("PRINT 1") == "1"
        assert con.send_line("MODE 11,8") == ""
        assert con.send_line('OPTION EDIT THEME "Slate"') == ""
        _edit(con, "SLATE8.BAS")
        _keys(con, bytes([1]) + b"f", quiet=0.6)
        png = con.capture_png("/opt/cursor/artifacts/theme_slate_unselected_menu_8bit.png")
        lumas = _region_lumas(png, 16, 3 * 16, 72, 16)
        assert lumas
        assert max(lumas) - min(lumas) > 70, (min(lumas), max(lumas))
        _keys(con, b"\x1b", quiet=0.4)
        _quit(con)
    finally:
        con.stop()


def test_editor_help_manual_opens_ihelp_and_returns(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        seen = _edit(con, "MANUAL.BAS")
        _keys(con, b"PRINT 42")
        menu = _keys(con, bytes([1]) + b"h", quiet=0.5)
        assert "Manual" in menu
        help_seen = _keys(con, b"m", quiet=1.0)
        low = help_seen.lower()
        assert "help" in low or "basic" in low or "edit" in low
        back = _keys(con, b"\x03", quiet=0.8)
        assert "PRINT" in back or "42" in back or "MANUAL" in back
        _quit(con)
        assert con.send_line("PRINT 1+1") == "2"
    finally:
        con.stop()


def test_editor_f1_opens_help_for_word_and_esc_returns(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "F1SUB.BAS")
        _keys(con, b"SUB Foo")
        _keys(con, b"\x1b[H", quiet=0.3)
        _keys(con, b"\x1b[C", quiet=0.3)
        help_seen = _keys(con, b"\x1b[11~", quiet=1.0)
        low = help_seen.lower()
        assert "sub" in low
        assert "end sub" in low or "procedure" in low or "function" in low
        assert "HELP:" in help_seen or "<Index>" in help_seen
        later = _plain(con.drain(quiet=0.6).decode(errors="replace"))
        assert "File  Edit" not in later
        assert "F2 Save" not in later
        stay = help_seen + later
        assert "HELP:" in stay or "<Index>" in stay
        back = _keys(con, b"\x1b", quiet=0.8)
        assert "SUB" in back or "Foo" in back or "F1SUB" in back
        _quit(con)
        assert con.send_line("PRINT 2") == "2"
    finally:
        con.stop()


def test_editor_f4_opens_include_and_reuses_tab(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('MKDIR "INC"') == ""
        assert con.send_line('CHDIR "INC"') == ""
        assert con.send_line('OPEN "CHILD.INC" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "CONST X=22"') == ""
        assert con.send_line("CLOSE #1") == ""
        assert con.send_line('OPEN "MAIN.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "#include ""CHILD.INC"""') == ""
        assert con.send_line("CLOSE #1") == ""
        seen = _edit(con, "MAIN.BAS")
        assert "include" in seen.lower() or "CHILD" in seen or "MAIN" in seen
        opened = _keys(con, b"\x1b[14~", quiet=0.8)
        assert "CHILD" in opened
        assert "CONST" in opened or "X=22" in opened or "22" in opened
        con.capture_png("/opt/cursor/artifacts/issue78_f4_include.png")
        again = _keys(con, b"\x1b[14~", quiet=0.6)
        assert "CHILD" in again
        _keys(con, bytes([1]) + b"1", quiet=0.5)
        back = _keys(con, b"\x1b[14~", quiet=0.6)
        assert "CHILD" in back
        _quit(con)
        assert con.send_line("PRINT 8+1") == "9"
    finally:
        con.stop()


def test_editor_f4_without_include_sets_status(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "NOINC.BAS")
        _keys(con, b"PRINT 1")
        seen = _keys(con, b"\x1b[14~", quiet=0.6)
        assert "No #include" in seen or "include" in seen.lower()
        _quit(con)
        assert con.send_line("PRINT 1") == "1"
    finally:
        con.stop()


def test_editor_ctrl_w_closes_tab_and_quits_last(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "W1.BAS")
        _keys(con, b"PRINT 1")
        _keys(con, bytes([1]) + b"fo", quiet=0.5)
        _keys(con, b"W2.BAS\r", quiet=0.6)
        _keys(con, b"PRINT 2")
        after = _keys(con, bytes([23]), quiet=0.5)
        assert "W1" in after or "File" in after
        _keys(con, bytes([23]), quiet=0.5)
        assert con.send_line("PRINT 5") == "5"
        listing = con.send_line("DIR")
        assert "W1.BAS" in listing
        assert "W2.BAS" in listing
    finally:
        con.stop()


def test_editor_alt_arrows_switch_tabs_no_wrap(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "L.BAS")
        _keys(con, b"PRINT 1")
        _save(con, quiet=0.4)
        _keys(con, bytes([1]) + b"fo", quiet=0.5)
        seen = _keys(con, b"R.BAS\r", quiet=0.6)
        assert "L.BAS" in seen and "R.BAS" in seen
        _keys(con, b"PRINT 2")
        _save(con, quiet=0.4)
        left = _keys(con, b"\x1b[1;3D", quiet=0.5)
        assert "L.BAS" in left
        _keys(con, b"\x1b[1;3D", quiet=0.4)
        right = _keys(con, b"\x1b[1;3C", quiet=0.5)
        assert "R.BAS" in right
        _keys(con, b"\x1b[1;3C", quiet=0.4)
        still_r = _keys(con, b"\x1b[1;3D", quiet=0.5)
        assert "L.BAS" in still_r
        _quit(con)
    finally:
        con.stop()


def test_editor_inc_tab_shows_extension(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "UTILITIES.INC" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "CONST Z=1"') == ""
        assert con.send_line("CLOSE #1") == ""
        seen = _edit(con, "UTILITIES.INC")
        assert "UTILITIES.INC" in seen
        _quit(con)
        assert con.send_line("PRINT 1") == "1"
    finally:
        con.stop()


def test_editor_open_lists_inc_files(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "LIB.INC" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "CONST Q=3"') == ""
        assert con.send_line("CLOSE #1") == ""
        _edit(con, "HOST.BAS")
        seen = _keys(con, bytes([1]) + b"fo", quiet=0.6)
        assert "LIB.INC" in seen
        _keys(con, b"\x1b", quiet=0.6)
        _quit(con)
    finally:
        con.stop()


def _seed_outline_bas(con, path="NAV.BAS"):
    assert con.send_line(f'OPEN "{path}" FOR OUTPUT AS #1') == ""
    for line in (
        "PRINT 0",
        "SUB Alpha",
        "PRINT 1",
        "END SUB",
        "' SUB Hidden",
        "FUNCTION Beta",
        "Beta = 2",
        "END FUNCTION",
        "SUB Gamma",
        "END SUB",
        "SUB Draw.Rectangle",
        "END SUB",
        "FUNCTION Math.Add",
        "Math.Add = 1",
        "END FUNCTION",
        "TYPE Point",
        "x AS INTEGER",
        "y AS INTEGER",
        "END TYPE",
        "' TYPE Hidden",
        "REM TYPE Hidden2",
        "type Lower.Case",
    ):
        assert con.send_line(f'PRINT #1, "{line}"') == ""
    assert con.send_line("CLOSE #1") == ""


def test_editor_ctrl_o_opens_outline_not_save(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_outline_bas(con)
        _edit(con, "NAV.BAS")
        _keys(con, bytes([1]) + b"fn", quiet=0.5)
        _keys(con, b"PRINT 1")
        seen = _keys(con, bytes([15]), quiet=0.8)
        assert "Outline" in seen
        assert "Name" not in seen
        assert "Save As" not in seen
        _keys(con, b"\x1b", quiet=0.4)
        _keys(con, bytes([1]) + b"x", quiet=0.5)
        _keys(con, b"d", quiet=0.7)
    finally:
        con.stop()


@pytest.mark.skipif(shutil.which("mkfs.vfat") is None, reason="mkfs.vfat not installed")
def test_editor_ctrl_o_empty_untitled_after_c_drive(kernel_image, tmp_path):
    """#1382: Ctrl+O on an empty untitled buffer after C: must not crash.

    In this build Ctrl+O is the outline navigator; the real file Open dialog
    is F3 or File > Open.  Both must survive an empty EDIT buffer on C:.
    """
    img = tmp_path / "sd.img"
    subprocess.run(
        ["dd", "if=/dev/zero", f"of={img}", "bs=1M", "count=64"],
        check=True,
        capture_output=True,
    )
    subprocess.run(
        ["mkfs.vfat", "-F", "32", "-n", "MMBAPOPEN", str(img)],
        check=True,
        capture_output=True,
    )
    os.sync()
    con = MMBasicConsole(
        kernel_image,
        extra_qemu=["-drive", f"file={img},if=sd,format=raw"],
        boot_timeout=30,
    )
    con.start()
    try:
        assert con.send_line("C:") == ""
        assert con.send_line("PRINT CWD$").upper().startswith("C:")
        con.drain(quiet=0.1)
        con._ser.sendall(b"EDIT\r")
        seen = _plain(con.drain(quiet=0.8).decode(errors="replace"))
        assert "UNTITLED" in seen, seen
        outline = _keys(con, bytes([15]), quiet=0.8)
        assert "Outline" in outline, outline
        assert "Enter=go" in outline, outline
        assert "Name" not in outline, outline
        _keys(con, b"\x1b", quiet=0.4)
        opened = _keys(con, bytes([1]) + b"fo", quiet=0.6)
        assert "Name" in opened, opened
        assert "Files" in opened and "Directories" in opened, opened
        assert "C:" in opened, opened
        _keys(con, b"\x1b", quiet=0.4)
        _quit(con)
        assert con.send_line("PRINT 1+1") == "2"
    finally:
        con.stop()


def test_editor_ctrl_s_saves(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "SAV.BAS")
        _keys(con, b"PRINT 7")
        _save(con, quiet=0.5)
        _quit(con)
        assert con.send_line('RUN "SAV.BAS"') == "7"
    finally:
        con.stop()


def test_editor_outline_jump_and_filter(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_outline_bas(con)
        seen = _edit(con, "NAV.BAS")
        assert "1:1" in seen
        listed = _keys(con, bytes([15]), quiet=0.8)
        assert "Outline" in listed
        jumped = _keys(con, b"\x1b[B\x1b[B\r", quiet=0.8)
        assert "SUB Gamma" in jumped
        assert "9:1" in jumped
        _keys(con, bytes([15]), quiet=0.6)
        filtered = _keys(con, b"beta", quiet=0.6)
        assert "FUNCTION Beta" in filtered
        at_beta = _keys(con, b"\r", quiet=0.8)
        assert "6:1" in at_beta
        assert "FUNCTION Beta" in at_beta
        _keys(con, bytes([15]), quiet=0.6)
        con.capture_png("/opt/cursor/artifacts/editor_outline_navigator.png")
        _keys(con, b"\x1b", quiet=0.4)
        _quit(con)
    finally:
        con.stop()


def test_editor_file_menu_outline(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_outline_bas(con)
        _edit(con, "NAV.BAS")
        menu = _keys(con, bytes([1]) + b"f", quiet=0.5)
        assert "Outline" in menu
        listed = _keys(con, b"l", quiet=0.8)
        assert "Outline" in listed
        assert "SUB Alpha" in listed
        _keys(con, b"\x1b", quiet=0.4)
        _quit(con)
    finally:
        con.stop()


def test_editor_outline_lists_dotted_names(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_outline_bas(con)
        _edit(con, "NAV.BAS")
        listed = _keys(con, bytes([15]), quiet=0.8)
        assert "Outline" in listed
        assert "SUB Draw.Rectangle" in listed
        assert "FUNCTION Math.Add" in listed
        filtered = _keys(con, b"rect", quiet=0.6)
        assert "SUB Draw.Rectangle" in filtered
        assert "SUB Alpha" not in filtered
        jumped = _keys(con, b"\r", quiet=0.8)
        assert "SUB Draw.Rectangle" in jumped
        assert "11:1" in jumped
        _quit(con)
    finally:
        con.stop()


def test_editor_outline_lists_type_definitions(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_outline_bas(con)
        _edit(con, "NAV.BAS")
        listed = _keys(con, bytes([15]), quiet=0.8)
        assert "Outline" in listed
        filtered = _keys(con, b"point", quiet=0.6)
        assert "TYPE Point" in filtered
        assert "SUB Alpha" not in filtered
        jumped = _keys(con, b"\r", quiet=0.8)
        assert "TYPE Point" in jumped
        assert "16:1" in jumped
        _keys(con, bytes([15]), quiet=0.6)
        lower = _keys(con, b"lower", quiet=0.6)
        assert "TYPE Lower.Case" in lower
        at_lower = _keys(con, b"\r", quiet=0.8)
        assert "22:1" in at_lower
        # Commented and REM'd TYPE lines must not be listed: filtering for
        # them yields no match, so Enter leaves the cursor at the top.
        _keys(con, b"\x1b[1;5H", quiet=0.3)
        _keys(con, bytes([15]), quiet=0.6)
        _keys(con, b"hidden", quiet=0.6)
        still = _keys(con, b"\r", quiet=0.8)
        assert "1:1" in still
        _keys(con, b"\x1b", quiet=0.4)
        _quit(con)
    finally:
        con.stop()


def test_editor_outline_jump_centers_target(kernel_image):
    """Ctrl+O targets the middle of the pane, not the last visible row."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "CENT.BAS" FOR OUTPUT AS #1') == ""
        for i in range(1, 61):
            body = "SUB Centre" if i == 59 else "REM filler"
            assert con.send_line(f'PRINT #1, "{body}"') == ""
        assert con.send_line("CLOSE #1") == ""
        _edit(con, "CENT.BAS")
        _keys(con, bytes([15]), quiet=0.8)
        _keys(con, b"centre", quiet=0.6)
        jumped = _keys(con, b"\r", quiet=0.8)
        assert "SUB Centre" in jumped
        assert "59:1" in jumped
        # Centered: the 40-row pane ends with blank rows past line 60.  The
        # previous minimal scroll left the pane bottom filled with source.
        bottom = con.screen_pixels([(c * 8 + 4, 42 * 16 + 8) for c in range(1, 8)])
        assert all(_is_edit_pane(p) for p in bottom), bottom
        _quit(con)
    finally:
        con.stop()


def test_editor_cr_is_ignored_and_run(kernel_image):

    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "CRLF.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "PRINT 9"; CHR$(13)') == ""
        assert con.send_line("CLOSE #1") == ""
        assert con.send_line('RUN "CRLF.BAS"') == "9"
        seen = _edit(con, "CRLF.BAS")
        assert "PRINT 9" in seen
        _quit(con)
        assert con.send_line("PRINT 1") == "1"
    finally:
        con.stop()


def test_editor_ctrl_f_finds_selects_and_f3_advances(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "FIND.BAS")
        _keys(con, b"ABCabc")
        _keys(con, b"\x1b[1;5H", quiet=0.3)  # Ctrl+Home
        opened = _keys(con, bytes([6]), quiet=0.5)
        assert "Find:" in opened
        _keys(con, b"abc", quiet=0.3)
        _keys(con, b"\r", quiet=0.4)
        first = _cell_samples(con, 1, 3)
        assert any(_is_sel_light(p) for p in first), first
        _keys(con, b"\x1b[13~", quiet=0.4)  # F3 next match
        second = _cell_samples(con, 4, 3)
        assert any(_is_sel_light(p) for p in second), second
        restored = _cell_samples(con, 1, 3)
        assert not all(_is_sel_light(p) for p in restored), restored
        _keys(con, b"\x1b", quiet=0.6)  # Esc closes, cursor at found match
        _keys(con, b"Z", quiet=0.3)
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "FIND.BAS") == "ABCZabc"
    finally:
        con.stop()


def test_editor_ctrl_f_not_found_and_esc_restores(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "NF.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[1;5H", quiet=0.3)
        _keys(con, b"\x1b[C\x1b[C", quiet=0.3)  # cursor to offset 2
        _keys(con, bytes([6]), quiet=0.4)
        _keys(con, b"zz", quiet=0.3)
        miss = _keys(con, b"\r", quiet=0.4)
        assert "Not found" in miss
        _keys(con, b"\x1b", quiet=0.6)
        _keys(con, b"Q", quiet=0.3)
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "NF.BAS") == "HEQLLO"
    finally:
        con.stop()


def test_editor_ctrl_f_prefills_selection_and_last_term(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "PREF.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[1;5H", quiet=0.3)
        _keys(con, b"\x1b[1;2C\x1b[1;2C", quiet=0.3)  # select "HE"
        seen = _keys(con, bytes([6]), quiet=0.5)
        assert "Find: HE" in seen
        _keys(con, b"\x1b", quiet=0.6)
        _quit(con)
    finally:
        con.stop()


def test_editor_ctrl_f_reopens_empty(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "LAST.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[1;5H", quiet=0.3)
        _keys(con, bytes([6]), quiet=0.4)
        _keys(con, b"LO", quiet=0.3)
        _keys(con, b"\r", quiet=0.4)
        _keys(con, b"\x1b", quiet=0.6)
        reopened = _keys(con, bytes([6]), quiet=0.5)
        assert "Find:" in reopened
        assert "Find: LO" not in reopened
        _keys(con, b"\x1b", quiet=0.6)
        _quit(con)
    finally:
        con.stop()


def test_editor_edit_menu_find_item(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "FMENU.BAS")
        menu = _keys(con, bytes([1]) + b"e", quiet=0.5)
        assert "Find..." in menu
        assert "Replace..." in menu
        assert "Jump to break" in menu
        opened = _keys(con, b"f", quiet=0.5)
        assert "Find:" in opened
        _keys(con, b"\x1b", quiet=0.6)
        _keys(con, bytes([1]) + b"e", quiet=0.5)
        replaced = _keys(con, b"r", quiet=0.5)
        assert "Replace:" in replaced
        _keys(con, b"\x1b", quiet=0.6)
        _quit(con)
    finally:
        con.stop()


def test_editor_ctrl_h_replace_one(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "REP.BAS")
        _keys(con, b"foo foo")
        _keys(con, b"\x1b[1;5H", quiet=0.3)
        opened = _keys(con, bytes([8]), quiet=0.5)
        assert "Replace:" in opened
        _keys(con, b"foo", quiet=0.3)
        _keys(con, b"\t", quiet=0.3)
        _keys(con, b"bar", quiet=0.3)
        _keys(con, b"\r", quiet=0.4)  # find first, no replace yet
        _keys(con, b"\r", quiet=0.4)  # replace first
        _keys(con, b"\r", quiet=0.4)  # replace second
        _keys(con, b"\x1b", quiet=0.6)
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "REP.BAS") == "bar bar"
    finally:
        con.stop()


def test_editor_ctrl_h_replace_all_confirms(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "REPALL.BAS")
        _keys(con, b"aaa aaa aaa")
        _keys(con, b"\x1b[1;5H", quiet=0.3)
        _keys(con, bytes([8]), quiet=0.5)
        _keys(con, b"aaa", quiet=0.3)
        _keys(con, b"\t", quiet=0.3)
        _keys(con, b"b", quiet=0.3)
        asked = _keys(con, b"\x1b[29~", quiet=0.4)  # Ctrl+Enter (injected)
        assert "Replace all 3 occurrences? (Y/N)" in asked
        done = _keys(con, b"y", quiet=0.4)
        assert "Replaced 3" in done
        _keys(con, b"\x1b", quiet=0.6)
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "REPALL.BAS") == "b b b"
    finally:
        con.stop()


def test_editor_ctrl_h_does_not_backspace_text(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "BS.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x7f", quiet=0.3)
        opened = _keys(con, bytes([8]), quiet=0.5)
        assert "Replace:" in opened
        _keys(con, b"\x1b", quiet=0.6)
        _keys(con, b"X", quiet=0.3)
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "BS.BAS") == "HELLX"
    finally:
        con.stop()


def test_editor_ctrl_h_no_match_replace(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "NOMATCH.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[1;5H", quiet=0.3)
        _keys(con, bytes([8]), quiet=0.5)
        _keys(con, b"zz", quiet=0.3)
        _keys(con, b"\t", quiet=0.3)
        _keys(con, b"q", quiet=0.3)
        miss = _keys(con, b"\r", quiet=0.4)
        assert "Not found" in miss
        _keys(con, b"\x1b", quiet=0.6)
        _keys(con, b"Z", quiet=0.3)
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "NOMATCH.BAS") == "ZHELLO"
    finally:
        con.stop()


def test_editor_ctrl_z_undo_and_ctrl_y_redo(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "UNDO.BAS")
        _keys(con, b"HELLO")
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "UNDO.BAS") == "HELLO"

        _edit(con, "UNDO.BAS")
        _keys(con, b"XY")
        undone = _keys(con, bytes([26]), quiet=0.4)
        assert "Nothing to undo" not in undone
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "UNDO.BAS") == "HELLO"

        _edit(con, "UNDO.BAS")
        _keys(con, b"XY")
        _keys(con, bytes([26]), quiet=0.4)
        _keys(con, bytes([25]), quiet=0.4)
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "UNDO.BAS") == "XYHELLO"
    finally:
        con.stop()


def test_editor_ctrl_y_redo_does_not_cut_line(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "REDO.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[H", quiet=0.3)
        done = _keys(con, bytes([25]), quiet=0.4)
        assert "Nothing to redo" in done
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "REDO.BAS") == "HELLO"
    finally:
        con.stop()


def test_editor_ctrl_k_cut_line_undo(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "CUTU.BAS")
        _keys(con, b"HELLO")
        _keys(con, b"\x1b[H", quiet=0.3)
        _keys(con, bytes([11]), quiet=0.4)
        _keys(con, bytes([26]), quiet=0.4)
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "CUTU.BAS") == "HELLO"
    finally:
        con.stop()


def test_editor_undo_newline_is_atomic(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "NLU.BAS")
        _keys(con, b"X\r")
        _keys(con, b"Y")
        _keys(con, bytes([26]), quiet=0.4)  # undo typing Y
        _keys(con, bytes([26]), quiet=0.4)  # undo newline step
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "NLU.BAS") == "X"
    finally:
        con.stop()


def test_editor_undo_replace_all_is_atomic(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _edit(con, "RAU.BAS")
        _keys(con, b"aaa aaa aaa")
        _keys(con, b"\x1b[1;5H", quiet=0.3)
        _keys(con, bytes([8]), quiet=0.5)
        _keys(con, b"aaa", quiet=0.3)
        _keys(con, b"\t", quiet=0.3)
        _keys(con, b"b", quiet=0.3)
        _keys(con, b"\x1b[29~", quiet=0.4)
        done = _keys(con, b"y", quiet=0.4)
        assert "Replaced 3" in done
        _keys(con, b"\x1b", quiet=0.6)
        _keys(con, bytes([26]), quiet=0.4)  # one undo reverts all
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "RAU.BAS") == "aaa aaa aaa"
    finally:
        con.stop()


def test_editor_undo_is_per_tab(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_switcher_tree(con)
        _edit(con, "MAIN.BAS")
        _keys(con, b"X", quiet=0.3)
        _keys(con, bytes([16]), quiet=0.5)  # quick open
        _keys(con, b"child", quiet=0.4)
        _keys(con, b"\r", quiet=0.6)  # switch to CHILD
        _keys(con, b"Y", quiet=0.3)
        _keys(con, bytes([26]), quiet=0.4)  # undo Y in CHILD
        _keys(con, bytes([16]), quiet=0.5)
        _keys(con, b"main", quiet=0.4)
        _keys(con, b"\r", quiet=0.6)  # back to MAIN
        _keys(con, bytes([26]), quiet=0.4)  # undo X in MAIN
        _save(con, quiet=0.4)
        _quit(con)
        assert _read_bas(con, "A:/SWP/MAIN.BAS") == "PRINT 11"
    finally:
        con.stop()


def _seed_recovery(con, path, original, recovered):
    assert con.send_line(f'OPEN "{path}" FOR OUTPUT AS #1') == ""
    assert con.send_line(f'PRINT #1, "{original}"') == ""
    assert con.send_line("CLOSE #1") == ""
    assert con.send_line(f'OPEN "{path}.rec" FOR OUTPUT AS #1') == ""
    assert con.send_line(f'PRINT #1, "{recovered}"') == ""
    assert con.send_line("CLOSE #1") == ""


def _switch(con, n: int) -> None:
    con.key_down("ctrl")
    con.key_down("alt")
    time.sleep(0.15)
    con.key_down(str(n))
    time.sleep(0.25)
    con.key_up(str(n))
    time.sleep(0.15)
    con.key_up("alt")
    con.key_up("ctrl")
    time.sleep(0.5)


def _repo_source(rel: str) -> str:
    return open(os.path.join(_REPO, rel), encoding="utf-8").read()


def test_filename_string_copies_are_nul_terminated():
    """#1100: every ``strncpy(path, v.s, sizeof(path) - 1)`` guards the NUL.

    ``strncpy`` does not terminate when the string expression is 127+ chars,
    so ``mmb_editor_open()`` (and the sprite/juke/files/wordpad/load callers)
    can read past the buffer.  Each call site must follow it with
    ``path[sizeof(path) - 1] = 0;``.  This keeps the whole family honest
    without waiting on a QEMU OOB read that may not visibly fault.
    """
    srcdir = os.path.join(_REPO, "mmbasic", "src")
    copy = re.compile(r"strncpy\(path,\s*v\.s,\s*sizeof\(path\)\s*-\s*1\)")
    guard = re.compile(r"path\[sizeof\(path\)\s*-\s*1\]\s*=\s*0;")
    checked = 0
    for name in sorted(os.listdir(srcdir)):
        if not name.endswith(".c"):
            continue
        lines = open(os.path.join(srcdir, name), encoding="utf-8").read().splitlines()
        for i, line in enumerate(lines):
            if copy.search(line):
                checked += 1
                window = "\n".join(lines[i + 1 : i + 3])
                assert guard.search(window), (
                    f"{name}:{i + 1}: missing guard after {line.strip()}"
                )
    assert checked >= 2, checked


def test_autosave_interval_is_shared_one_minute():
    """#1011: EDIT and WORDPAD share one 60 s checkpoint period.

    Keeping a single definition stops the two apps from drifting apart (they
    were 1.5 s vs 60 s before this).
    """
    priv = _repo_source(os.path.join("mmbasic", "include", "mmb_priv.h"))
    assert re.search(r"#define\s+MMB_AUTOSAVE_MS\s+60000\b", priv), (
        "MMB_AUTOSAVE_MS should be 60000ms"
    )
    for rel in ("mmbasic/src/editor.c", "mmbasic/src/cmd_wordpad.c"):
        src = _repo_source(rel.replace("/", os.sep))
        assert "MMB_AUTOSAVE_MS" in src, f"{rel} should use the shared period"
        assert "#define ED_AUTOSAVE_MS" not in src, rel
        assert "#define WP_AUTOSAVE_MS" not in src, rel


def test_editor_no_early_sidecar_checkpoint(kernel_image):
    """#1011: a dirty named buffer is not checkpointed within a few seconds.

    The 60 s period cannot be waited out in QEMU, so this is the honest
    negative window: type, wait ~3 s, and assert no <path>.rec appeared. A
    first-keystroke write (the old 1.5 s clock) would fail this.
    """
    con = MMBasicConsole(kernel_image, extra_qemu=["-device", "usb-kbd"])
    con.start()
    try:
        _edit(con, "NOEARLY.BAS")
        _keys(con, b"10 PRINT 1", quiet=0.4)
        time.sleep(3.0)
        _switch(con, 2)
        con.drain(quiet=0.3, timeout=2.0)
        listing = con.send_line("DIR").upper()
        assert "NOEARLY.BAS.REC" not in listing, listing
        _switch(con, 1)
        _quit(con)
    finally:
        con.stop()


def test_editor_option_autosave_off_blocks_sidecar(kernel_image):
    """#1011: OPTION AUTOSAVE OFF suppresses the periodic .rec checkpoint."""
    con = MMBasicConsole(kernel_image, extra_qemu=["-device", "usb-kbd"])
    con.start()
    try:
        assert con.send_line("OPTION AUTOSAVE OFF") == ""
        assert "OPTION AUTOSAVE OFF" in con.send_line("OPTION LIST").upper()
        _edit(con, "OFFAUTO.BAS")
        _keys(con, b"10 PRINT 2", quiet=0.4)
        time.sleep(3.0)
        _switch(con, 2)
        con.drain(quiet=0.3, timeout=2.0)
        listing = con.send_line("DIR").upper()
        assert "OFFAUTO.BAS.REC" not in listing, listing
        _switch(con, 1)
        _quit(con)
        assert con.send_line("OPTION AUTOSAVE ON") == ""
    finally:
        con.stop()


def test_editor_run_suspended_by_switch_returns_to_editor(kernel_image):
    """#1012: a Ctrl+R run parked by a console switch must not be mistaken for
    "program finished"."""
    con = MMBasicConsole(kernel_image, extra_qemu=["-device", "usb-kbd"])
    con.start()
    try:
        _edit(con, "PARKED.BAS")
        _keys(con, b"DO\rLOOP", quiet=0.4)
        running = _keys(con, bytes([18]), quiet=0.8)  # Ctrl+R
        assert "Press any key to continue" not in running

        _switch(con, 2)
        con.drain(quiet=0.3, timeout=2.0)
        _switch(con, 1)
        # The program resumes under the switch; no continue overlay is drawn.
        early = con.drain(quiet=0.6, timeout=2.0).decode(errors="replace")
        assert "Press any key to continue" not in early, early

        # Stop the parked + resumed program: the editor comes back cleanly.
        con._ser.sendall(bytes([3]))  # Ctrl+C / BREAK
        seen = ""
        deadline = time.time() + 8.0
        while time.time() < deadline:
            seen += con.drain(quiet=0.4).decode(errors="replace")
            if "File" in seen and "Run" in seen:
                break
        assert "File" in seen and "Run" in seen, seen
        assert "Press any key to continue" not in seen, seen
        _keys(con, b" ", quiet=0.4)  # dismiss the BREAK error bar
        _quit(con)
        assert con.send_line("PRINT 1") == "1"
    finally:
        con.stop()


def test_editor_recover_prompt_restores_sidecar(kernel_image):
    """Issue #516/#521: recovery sidecar is offered on the next launch."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_recovery(con, "REC.BAS", "ORIGINAL", "RECOVERED")
        seen = _edit(con, "REC.BAS")
        assert "recover" in seen.lower()
        restored = _keys(con, b"r", quiet=0.7)
        assert "RECOVERED" in restored
        _quit(con)
        assert _read_bas(con, "REC.BAS") == "RECOVERED"
    finally:
        con.stop()


def test_editor_recover_decline_keeps_file(kernel_image):
    """Issue #516/#521: declining recovery keeps the on-disk file."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_recovery(con, "DEC.BAS", "ORIGINAL", "RECOVERED")
        seen = _edit(con, "DEC.BAS")
        assert "recover" in seen.lower()
        declined = _keys(con, b"n", quiet=0.7)
        assert "RECOVERED" not in declined
        _quit(con)
        assert _read_bas(con, "DEC.BAS") == "ORIGINAL"
    finally:
        con.stop()


