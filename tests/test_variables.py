"""QuickBasic/PicoMite variable and type gaps: SWAP, REDIM [PRESERVE],
DIM SHARED, COMMON."""

from ihelp_util import dump_topic


def test_swap_numbers_and_strings(console):
    assert console.send_line("NEW") == ""
    assert console.send_line("A = 1 : B = 2") == ""
    assert console.send_line("SWAP A, B") == ""
    assert console.send_line("PRINT A; B") == "21"
    assert console.send_line('S$ = "L" : T$ = "R"') == ""
    assert console.send_line("SWAP S$, T$") == ""
    assert console.send_line("PRINT S$; T$") == "RL"


def test_swap_array_elements(console):
    assert console.send_line("NEW") == ""
    assert console.send_line("DIM N$(1)") == ""
    assert console.send_line('N$(0) = "left"') == ""
    assert console.send_line('N$(1) = "right"') == ""
    assert console.send_line("SWAP N$(0), N$(1)") == ""
    assert console.send_line("PRINT N$(0); N$(1)") == "rightleft"


def test_swap_type_mismatch(console):
    assert console.send_line("NEW") == ""
    assert console.send_line('A = 1 : B$ = "x"') == ""
    err = console.send_line("SWAP A, B$")
    assert "TYPE MISMATCH" in err.upper()


def test_redim_discards_without_preserve(console):
    assert console.send_line("NEW") == ""
    assert console.send_line("DIM A(2)") == ""
    assert console.send_line("A(0) = 5") == ""
    assert console.send_line("REDIM A(4)") == ""
    assert console.send_line("PRINT A(0)") == "0"
    assert console.send_line("PRINT A(4)") == "0"


def test_redim_creates_new_array(console):
    assert console.send_line("NEW") == ""
    assert console.send_line("REDIM B(3)") == ""
    assert console.send_line("B(2) = 9") == ""
    assert console.send_line("PRINT B(2)") == "9"


def test_redim_preserve_numeric(console):
    assert console.send_line("NEW") == ""
    assert console.send_line("DIM A(2)") == ""
    assert console.send_line("A(0) = 1 : A(1) = 2 : A(2) = 3") == ""
    assert console.send_line("REDIM PRESERVE A(4)") == ""
    assert console.send_line("PRINT A(0) + A(1) + A(2)") == "6"
    assert console.send_line("PRINT A(3); A(4)") == "00"
    assert console.send_line("REDIM PRESERVE A(1)") == ""
    assert console.send_line("PRINT A(0); A(1)") == "12"
    assert console.send_line("PRINT BOUND(A())") == "1"


def test_redim_preserve_strings(console):
    assert console.send_line("NEW") == ""
    assert console.send_line("DIM S$(2)") == ""
    assert console.send_line('S$(0) = "a" : S$(1) = "bb" : S$(2) = "ccc"') == ""
    assert console.send_line("REDIM PRESERVE S$(4)") == ""
    assert console.send_line("PRINT S$(0); S$(1); S$(2)") == "abbccc"
    assert console.send_line('PRINT "["; S$(4); "]"') == "[]"


def test_redim_preserve_2d_last_dim(console):
    assert console.send_line("NEW") == ""
    assert console.send_line("DIM M(1, 2)") == ""
    assert console.send_line("M(0, 0) = 1 : M(0, 1) = 2 : M(0, 2) = 3") == ""
    assert console.send_line("M(1, 0) = 4 : M(1, 1) = 5 : M(1, 2) = 6") == ""
    assert console.send_line("REDIM PRESERVE M(1, 4)") == ""
    assert console.send_line("PRINT M(0, 0); M(0, 1); M(0, 2); M(1, 0); M(1, 3)") == "12340"


def test_redim_preserve_other_dim_errors(console):
    assert console.send_line("NEW") == ""
    assert console.send_line("DIM M(1, 2)") == ""
    err = console.send_line("REDIM PRESERVE M(3, 2)")
    assert "DIMENSION" in err.upper()


def test_dim_and_redim_shared(console):
    assert console.send_line("NEW") == ""
    assert console.send_line("DIM SHARED X(2)") == ""
    assert console.send_line("X(0) = 7") == ""
    assert console.send_line("PRINT X(0)") == "7"
    assert console.send_line("REDIM SHARED Y(3)") == ""
    assert console.send_line("Y(3) = 8") == ""
    assert console.send_line("PRINT Y(3)") == "8"


def test_common_declares_variables(console):
    assert console.send_line("NEW") == ""
    assert console.send_line("COMMON FOO, BAR") == ""
    assert console.send_line("FOO = 5 : BAR$ = \"hi\"") == ""
    assert console.send_line("PRINT FOO") == "5"
    assert console.send_line("PRINT BAR$") == "hi"
    assert console.send_line("COMMON SHARED BAZ") == ""
    assert console.send_line("BAZ = 3") == ""
    assert console.send_line("PRINT BAZ") == "3"


def test_local_is_scoped_to_sub(console):
    """#658: a callee's LOCAL must not clobber the caller's same-named local."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 SUB INNER") == ""
    assert console.send_line("20 LOCAL X") == ""
    assert console.send_line("30 X=99") == ""
    assert console.send_line("40 END SUB") == ""
    assert console.send_line("50 SUB OUTER") == ""
    assert console.send_line("60 LOCAL X") == ""
    assert console.send_line("70 X=1") == ""
    assert console.send_line("80 INNER") == ""
    assert console.send_line("90 PRINT X") == ""
    assert console.send_line("100 END SUB") == ""
    assert console.send_line("110 OUTER") == ""
    assert console.send_line("RUN") == "1"


def test_local_does_not_clobber_argument(console):
    """#658: a callee's LOCAL must not overwrite the caller's argument slot."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 SUB INNER(P$)") == ""
    assert console.send_line("20 LOCAL N%") == ""
    assert console.send_line("30 N%=14") == ""
    assert console.send_line("40 END SUB") == ""
    assert console.send_line("50 SUB OUTER(P$, N%)") == ""
    assert console.send_line("60 INNER(P$)") == ""
    assert console.send_line("70 PRINT N%") == ""
    assert console.send_line("80 END SUB") == ""
    assert console.send_line('90 OUTER "x", 7') == ""
    assert console.send_line("RUN") == "7"


def test_local_string_scoped_to_sub(console):
    """#658: string locals are restored too."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 SUB INNER") == ""
    assert console.send_line("20 LOCAL S$") == ""
    assert console.send_line('30 S$="inner"') == ""
    assert console.send_line("40 END SUB") == ""
    assert console.send_line("50 SUB OUTER") == ""
    assert console.send_line("60 LOCAL S$") == ""
    assert console.send_line('70 S$="outer"') == ""
    assert console.send_line("80 INNER") == ""
    assert console.send_line("90 PRINT S$") == ""
    assert console.send_line("100 END SUB") == ""
    assert console.send_line("110 OUTER") == ""
    assert console.send_line("RUN") == "outer"


def test_local_array_scoped_to_sub(console):
    """#658: a LOCAL array gets its own dimensions and is restored on return."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 DIM A(2)") == ""
    assert console.send_line("20 A(0)=5") == ""
    assert console.send_line("30 SUB INNER") == ""
    assert console.send_line("40 LOCAL A(3)") == ""
    assert console.send_line("50 A(0)=11") == ""
    assert console.send_line("60 END SUB") == ""
    assert console.send_line("70 INNER") == ""
    assert console.send_line("80 PRINT A(0)") == ""
    assert console.send_line("RUN") == "5"


def test_local_in_loop_resets_between_calls(console):
    """#658: a LOCAL re-declared in a frame keeps its value within the call,
    but starts fresh on the next call."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 SUB COUNT") == ""
    assert console.send_line("20 FOR I=1 TO 3") == ""
    assert console.send_line("30 LOCAL T") == ""
    assert console.send_line("40 T=T+1") == ""
    assert console.send_line("50 NEXT I") == ""
    assert console.send_line("60 PRINT T") == ""
    assert console.send_line("70 END SUB") == ""
    assert console.send_line("80 COUNT") == ""
    assert console.send_line("90 COUNT") == ""
    assert console.send_line("RUN") == "3\n3"


def test_local_shadow_in_hot_loop_keeps_global_value(console):
    """#1368: a cached LET in the caller must not replay against the LOCAL
    slot while a callee shadows the same name, and the global must return."""
    assert console.send_line("NEW") == ""
    assert console.send_line("OPTION TRACECACHE ON") == ""
    assert console.send_line("10 SUB SHADOW") == ""
    assert console.send_line("20 LOCAL X") == ""
    assert console.send_line("30 X = 100") == ""
    assert console.send_line("40 END SUB") == ""
    assert console.send_line("50 X = 5") == ""
    assert console.send_line("60 FOR I = 1 TO 5") == ""
    assert console.send_line("70 X = X + 1") == ""
    assert console.send_line("80 SHADOW") == ""
    assert console.send_line("90 NEXT I") == ""
    assert console.send_line("100 PRINT X") == ""
    assert console.send_line("RUN") == "10"


def test_local_array_shadow_in_hot_loop_keeps_global(console):
    """#1368: the same slot-generation rule protects a cached array access."""
    assert console.send_line("NEW") == ""
    assert console.send_line("OPTION TRACECACHE ON") == ""
    assert console.send_line("10 DIM A(2)") == ""
    assert console.send_line("20 A(1) = 7") == ""
    assert console.send_line("30 SUB SHADOW") == ""
    assert console.send_line("40 LOCAL A(3)") == ""
    assert console.send_line("50 A(1) = 99") == ""
    assert console.send_line("60 END SUB") == ""
    assert console.send_line("70 FOR I = 1 TO 3") == ""
    assert console.send_line("80 A(1) = A(1) + 1") == ""
    assert console.send_line("90 SHADOW") == ""
    assert console.send_line("100 NEXT I") == ""
    assert console.send_line("110 PRINT A(1)") == ""
    assert console.send_line("RUN") == "10"


def test_local_fresh_with_many_globals(console):
    """#1328: a fresh LOCAL still binds and restores correctly when the table
    already holds hundreds of globals (which used to slow LOCAL linearly)."""
    assert console.send_line("NEW") == ""
    names = [f"GV{i}" for i in range(1, 401)]
    for i in range(0, len(names), 8):
        assert console.send_line("DIM INTEGER " + ", ".join(names[i : i + 8])) == ""
    assert console.send_line("DIM INTEGER TOTAL, G") == ""
    assert console.send_line("10 SUB PICK") == ""
    assert console.send_line("20 LOCAL Q, G") == ""
    assert console.send_line("30 Q = Q + 1") == ""
    assert console.send_line("40 G = G + 100") == ""
    assert console.send_line("50 TOTAL = TOTAL + Q") == ""
    assert console.send_line("60 END SUB") == ""
    assert console.send_line("100 G = 7 : GV400 = 400") == ""
    assert console.send_line("110 FOR I = 1 TO 3 : PICK : NEXT I") == ""
    assert console.send_line("120 PRINT TOTAL") == ""
    assert console.send_line("130 PRINT G") == ""
    assert console.send_line("140 PRINT GV400") == ""
    out = console.send_line("RUN")
    lines = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert lines == ["3", "7", "400"], out


def test_local_float_does_not_break_nested_integer_param(console):
    """#1557: a caller's LOCAL FLOAT must not capture a nested SUB's same-named
    untyped (default integer) parameter."""
    assert console.send_line("NEW") == ""
    lines = [
        "10 OPTION EXPLICIT",
        "20 OPTION DEFAULT INTEGER",
        "30 SUB HB(C, R)",
        '40 PRINT "hb"; C; ","; R',
        "50 END SUB",
        "60 SUB MID",
        "70 HB(1, 2)",
        "80 END SUB",
        "90 SUB TOP",
        "100 LOCAL FLOAT S, C",
        "110 C = 0.5",
        "120 MID",
        '130 PRINT "top c="; C',
        "140 END SUB",
        "150 TOP",
        '160 PRINT "done"',
        "170 END",
    ]
    for line in lines:
        assert console.send_line(line) == ""
    out = console.send_line("RUN")
    assert "?" not in out, out
    got = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert got == ["hb1,2", "top c=0.5", "done"], out


def test_nested_params_shadow_caller_locals_across_types(console):
    """#1557: string/float/integer locals in a caller must not capture
    same-named parameters of a nested SUB, and caller locals survive."""
    assert console.send_line("NEW") == ""
    lines = [
        "10 OPTION EXPLICIT",
        "20 OPTION DEFAULT INTEGER",
        "30 SUB LEAF(I, T, F AS FLOAT)",
        "40 PRINT \"leaf\"; I; \",\"; T; \",\"; F",
        "50 I = I + 10 : T = T + 1 : F = F + 0.25",
        "60 PRINT \"leaf2\"; I; \",\"; T; \",\"; F",
        "70 END SUB",
        "80 SUB MID",
        "90 LEAF(3, 4, 2.5)",
        "100 END SUB",
        "110 SUB TOP",
        "120 LOCAL FLOAT I, F",
        "130 LOCAL STRING T",
        "140 I = 1.5 : F = 9.5 : T = \"outer\"",
        "150 MID",
        '160 PRINT "top"; I; ","; T; ","; F',
        "170 END SUB",
        "180 TOP",
        "190 END",
    ]
    for line in lines:
        assert console.send_line(line) == ""
    out = console.send_line("RUN")
    assert "?" not in out, out
    got = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert got == ["leaf3,4,2.5", "leaf213,5,2.75", "top1.5,outer,9.5"], out


def test_nested_params_shadow_caller_locals_reverse_types(console):
    """#1557: an integer caller local must not capture a nested SUB's
    AS FLOAT / AS STRING parameters of the same name."""
    assert console.send_line("NEW") == ""
    lines = [
        "10 OPTION EXPLICIT",
        "20 OPTION DEFAULT INTEGER",
        "30 SUB LEAF(F AS FLOAT, S AS STRING)",
        '40 PRINT "leaf"; F; ","; S',
        "50 END SUB",
        "60 SUB MID",
        "70 LEAF(2.5, \"inner\")",
        "80 END SUB",
        "90 SUB TOP",
        "100 LOCAL INTEGER F",
        "110 LOCAL INTEGER S",
        "120 F = 7 : S = 8",
        "130 MID",
        '140 PRINT "top"; F; ","; S',
        "150 END SUB",
        "160 TOP",
        "170 END",
    ]
    for line in lines:
        assert console.send_line(line) == ""
    out = console.send_line("RUN")
    assert "?" not in out, out
    got = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert got == ["leaf2.5,inner", "top7,8"], out


def test_global_float_does_not_capture_default_integer_param(console):
    """#1557: the same scope leak through a global of another type."""
    assert console.send_line("NEW") == ""
    lines = [
        "10 OPTION EXPLICIT",
        "20 OPTION DEFAULT INTEGER",
        "30 DIM FLOAT G",
        "40 G = 4.5",
        "50 SUB SHOW(G)",
        '60 PRINT "g="; G',
        "70 END SUB",
        "80 SHOW(6)",
        '90 PRINT "outer="; G',
        "100 END",
    ]
    for line in lines:
        assert console.send_line(line) == ""
    out = console.send_line("RUN")
    assert "?" not in out, out
    got = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert got == ["g=6", "outer=4.5"], out


def test_omitted_untyped_param_bound_under_explicit(console):
    """#1566: an omitted untyped parameter whose type comes from OPTION
    DEFAULT is bound under OPTION EXPLICIT instead of ?UNDECLARED."""
    assert console.send_line("NEW") == ""
    lines = [
        "10 OPTION EXPLICIT",
        "20 OPTION DEFAULT INTEGER",
        "30 SUB F(X)",
        '40 PRINT "x="; X',
        "50 END SUB",
        "60 F()",
        '70 PRINT "done"',
        "80 END",
    ]
    for line in lines:
        assert console.send_line(line) == ""
    out = console.send_line("RUN")
    assert "?" not in out, out
    got = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert got == ["x=0", "done"], out


def test_omitted_suffixed_param_bound_under_explicit(console):
    """#1566: an omitted suffixed parameter is bound under OPTION EXPLICIT."""
    assert console.send_line("NEW") == ""
    lines = [
        "10 OPTION EXPLICIT",
        "20 OPTION DEFAULT INTEGER",
        "30 SUB G(X%)",
        '40 PRINT "x="; X%',
        "50 END SUB",
        "60 G()",
        '70 PRINT "done"',
        "80 END",
    ]
    for line in lines:
        assert console.send_line(line) == ""
    out = console.send_line("RUN")
    assert "?" not in out, out
    got = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert got == ["x=0", "done"], out


def test_omitted_untyped_function_param_bound_under_explicit(console):
    """#1566: the same binding applies to FUNCTION parameters."""
    assert console.send_line("NEW") == ""
    lines = [
        "10 OPTION EXPLICIT",
        "20 OPTION DEFAULT INTEGER",
        "30 FUNCTION H(N)",
        "40 H = N + 1",
        "50 END FUNCTION",
        "60 PRINT H()",
        '70 PRINT "done"',
        "80 END",
    ]
    for line in lines:
        assert console.send_line(line) == ""
    out = console.send_line("RUN")
    assert "?" not in out, out
    got = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert got == ["1", "done"], out


def test_error_in_sub_restores_caller_local(console):
    """#692: a trapped error unwinds the SUB frame, so the caller's LOCAL
    binding comes back before the ON ERROR handler runs."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 ON ERROR GOTO 500") == ""
    assert console.send_line("20 SUB LEAF") == ""
    assert console.send_line("30 LOCAL X") == ""
    assert console.send_line("40 X = 99") == ""
    assert console.send_line("50 DIM A(2)") == ""
    assert console.send_line("60 A(5) = 1") == ""
    assert console.send_line("70 END SUB") == ""
    assert console.send_line("100 X = 5") == ""
    assert console.send_line("110 LEAF") == ""
    assert console.send_line('120 PRINT "after X="; X') == ""
    assert console.send_line("130 END") == ""
    assert console.send_line('500 PRINT "handler X="; X') == ""
    assert console.send_line("510 RESUME 120") == ""
    out = console.send_line("RUN")
    lines = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert lines == ["handler X=5", "after X=5"], out


def test_error_in_sub_restores_caller_argument(console):
    """#692: a trapped error restores the caller's argument slot too, so a
    SUB that overwrote a global of the same name leaves it intact."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 ON ERROR GOTO 500") == ""
    assert console.send_line("20 SUB LEAF(P$)") == ""
    assert console.send_line("30 DIM A(2)") == ""
    assert console.send_line("40 A(5) = 1") == ""
    assert console.send_line("50 END SUB") == ""
    assert console.send_line('100 P$ = "orig"') == ""
    assert console.send_line('110 LEAF "changed"') == ""
    assert console.send_line('120 PRINT "after P$="; P$') == ""
    assert console.send_line("130 END") == ""
    assert console.send_line('500 PRINT "handler P$="; P$') == ""
    assert console.send_line("510 RESUME 120") == ""
    out = console.send_line("RUN")
    lines = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert lines == ["handler P$=orig", "after P$=orig"], out


def test_error_in_nested_sub_restores_every_frame(console):
    """#692: nested SUB calls are all unwound, not just the innermost one."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 ON ERROR GOTO 500") == ""
    assert console.send_line("20 SUB OUTER") == ""
    assert console.send_line("30 LOCAL X") == ""
    assert console.send_line("40 X = 77") == ""
    assert console.send_line("50 INNER") == ""
    assert console.send_line("60 END SUB") == ""
    assert console.send_line("70 SUB INNER") == ""
    assert console.send_line("80 DIM A(2)") == ""
    assert console.send_line("90 A(5) = 1") == ""
    assert console.send_line("100 END SUB") == ""
    assert console.send_line("110 X = 5") == ""
    assert console.send_line("120 OUTER") == ""
    assert console.send_line('130 PRINT "after X="; X') == ""
    assert console.send_line("140 END") == ""
    assert console.send_line('500 PRINT "handler X="; X') == ""
    assert console.send_line("510 RESUME 130") == ""
    out = console.send_line("RUN")
    lines = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert lines == ["handler X=5", "after X=5"], out


def test_error_in_function_restores_caller_local(console):
    """#692: a FUNCTION frame is unwound on a trapped error as well."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 ON ERROR GOTO 500") == ""
    assert console.send_line("20 FUNCTION FN(N)") == ""
    assert console.send_line("30 LOCAL X") == ""
    assert console.send_line("40 X = N * 10") == ""
    assert console.send_line("50 DIM A(2)") == ""
    assert console.send_line("60 A(5) = 1") == ""
    assert console.send_line("70 FN = 0") == ""
    assert console.send_line("80 END FUNCTION") == ""
    assert console.send_line("100 X = 5") == ""
    assert console.send_line("110 R = FN(3)") == ""
    assert console.send_line('120 PRINT "after X="; X') == ""
    assert console.send_line("130 END") == ""
    assert console.send_line('500 PRINT "handler X="; X') == ""
    assert console.send_line("510 RESUME 120") == ""
    out = console.send_line("RUN")
    lines = [ln.strip() for ln in out.replace("\r", "\n").split("\n") if ln.strip()]
    assert lines == ["handler X=5", "after X=5"], out


def test_sub_argument_as_string(console):
    """#682: an unsuffixed SUB argument declared AS STRING is a string."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 SUB SHOW(A AS STRING)") == ""
    assert console.send_line("20 PRINT A") == ""
    assert console.send_line("30 END SUB") == ""
    assert console.send_line('40 SHOW "hello"') == ""
    assert console.send_line("RUN") == "hello"


def test_sub_argument_as_string_with_parens(console):
    """#682: the same binding works for a parenthesised call."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 SUB SHOW(A AS STRING)") == ""
    assert console.send_line('20 PRINT A + "!"') == ""
    assert console.send_line("30 END SUB") == ""
    assert console.send_line('40 SHOW("hi")') == ""
    assert console.send_line("RUN") == "hi!"


def test_sub_argument_as_integer(console):
    """#682: AS INTEGER on an unsuffixed SUB argument keeps the value."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 SUB SHOW(A AS INTEGER)") == ""
    assert console.send_line("20 PRINT A * 2") == ""
    assert console.send_line("30 END SUB") == ""
    assert console.send_line("40 SHOW 21") == ""
    assert console.send_line("RUN") == "42"


def test_sub_argument_as_float(console):
    """#682: AS FLOAT on an unsuffixed SUB argument keeps the value."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 SUB SHOW(A AS FLOAT)") == ""
    assert console.send_line("20 PRINT A + 0.5") == ""
    assert console.send_line("30 END SUB") == ""
    assert console.send_line("40 SHOW 5") == ""
    assert console.send_line("RUN") == "5.5"


def test_function_argument_as_string(console):
    """#682: AS STRING also binds FUNCTION arguments, not just SUBs."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 FUNCTION LEN2(A AS STRING)") == ""
    assert console.send_line("20 LEN2 = LEN(A)") == ""
    assert console.send_line("30 END FUNCTION") == ""
    assert console.send_line('40 PRINT LEN2("abcd")') == ""
    assert console.send_line("RUN") == "4"


def test_sub_argument_as_string_restores_caller(console):
    """#682: a typed argument is restored after the call returns."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 SUB SHOW(A AS STRING)") == ""
    assert console.send_line("20 PRINT A") == ""
    assert console.send_line("30 END SUB") == ""
    assert console.send_line('40 A$ = "outer"') == ""
    assert console.send_line('50 SHOW "inner"') == ""
    assert console.send_line("60 PRINT A$") == ""
    assert console.send_line("RUN") == "inner\nouter"


def test_quit_keyword_rejected_as_local_name(console):
    """#1334: LOCAL QUIT must not silently run the QUIT command."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 SUB S2") == ""
    assert console.send_line("20 LOCAL QUIT") == ""
    assert console.send_line('30 PRINT "before"') == ""
    assert console.send_line("40 QUIT = 0") == ""
    assert console.send_line('50 PRINT "after"') == ""
    assert console.send_line("60 END SUB") == ""
    assert console.send_line("70 S2") == ""
    err = console.send_line("RUN")
    assert "NAME CONFLICT" in err.upper()
    assert "RESERVED COMMAND" in err.upper()
    assert console.send_line('PRINT "SURVIVED"') == "SURVIVED"


def test_quit_keyword_rejected_as_dim_name(console):
    """#1334: DIM QUIT is rejected instead of hijacking the assignment."""
    assert console.send_line("NEW") == ""
    err = console.send_line("DIM QUIT")
    assert "NAME CONFLICT" in err.upper()
    assert "RESERVED COMMAND" in err.upper()
    assert console.send_line('PRINT "SURVIVED"') == "SURVIVED"


def test_bare_quit_assignment_does_not_run_quit(console):
    """#1337: an undeclared QUIT = 0 is a name conflict, not a QUIT."""
    assert console.send_line("NEW") == ""
    assert console.send_line("10 QUIT = 0") == ""
    assert console.send_line('20 PRINT "after"') == ""
    err = console.send_line("RUN")
    assert "NAME CONFLICT" in err.upper()
    assert "RESERVED COMMAND" in err.upper()
    assert "AFTER" not in err.upper()
    assert console.send_line('PRINT "SURVIVED"') == "SURVIVED"


def test_sub_param_const_collision_is_named(console):
    """#1335: the ?CONST error names the parameter and the SUB."""
    assert console.send_line("NEW") == ""
    assert console.send_line('10 CONST BIG$ = "abc"') == ""
    assert console.send_line("20 SUB S1(BIG$)") == ""
    assert console.send_line("30 PRINT BIG$") == ""
    assert console.send_line("40 END SUB") == ""
    assert console.send_line('50 S1("x")') == ""
    err = console.send_line("RUN")
    assert "CONST BIG$" in err.upper()
    assert "PARAMETER OF S1" in err.upper()
    assert console.send_line('PRINT "SURVIVED"') == "SURVIVED"


def test_help_variable_gaps(console):
    out = dump_topic(console, "REDIM")
    assert "PRESERVE" in out
    out = dump_topic(console, "SWAP")
    assert "SWAP" in out
    out = dump_topic(console, "COMMON")
    assert "COMMON" in out
    dim = dump_topic(console, "DIM")
    assert "SHARED" in dim


def test_suffixed_colour_named_variables_read(console):
    """#1307: a type suffix makes a colour-named identifier a variable."""
    assert console.send_line("NEW") == ""
    assert console.send_line("DIM grey% = 5") == ""
    assert console.send_line("PRINT grey%") == "5"
    assert console.send_line("PRINT grey% + 1") == "6"
    assert console.send_line('DIM red$ LENGTH 4') == ""
    assert console.send_line('red$ = "hi"') == ""
    assert console.send_line("PRINT red$") == "hi"
    assert console.send_line("DIM blue! = 1.5") == ""
    assert console.send_line("PRINT blue!") == "1.5"


def test_unsuffixed_colour_constants_still_resolve(console):
    """#1307: the colour constants themselves keep their values."""
    assert console.send_line("NEW") == ""
    assert console.send_line("PRINT RED") == "11141120"
    assert console.send_line("PRINT grey") == "8421504"
    assert console.send_line("PRINT RED + BLUE") == "11141290"
