"""The list that our arm64 steam_api.dll is made with (src/steamgames/dotnet/steam_table.py), from a small folder that looks like Proton's lsteamclient."""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "src", "steamgames", "dotnet"))
import steam_table  # noqa: E402

HEADER = """
class ISteamThing
{
public:
	virtual CSteamID GetID() = 0;
	// two of one name: each has its own in steam_api.dll
	%sFLAT_NAME( GetNumberInt )
	virtual bool GetNumber( const char *pchName, int32 *pData ) = 0;
	%sFLAT_NAME( GetNumberFloat )
	virtual bool GetNumber( const char *pchName, float fData ) = 0;
	virtual const char *GetName( uint64 id ) = 0;
	virtual bool GetDetails( uint64 id, char **ppchName ) = 0;
	virtual void Listen( void (*pFunc)( int ) ) = 0;
	virtual void Odd( Large_t large ) = 0;
};
#define STEAMTHING_INTERFACE_VERSION "SteamThing002"
"""
FUNCTIONS = [  # as lsteamclient names it, what it gives, its arguments, the fields of its structure after the interface
    ("GetID", "CSteamID *", ", CSteamID *_ret", ["CSteamID *_ret"]),
    ("GetNumber", "int8_t", ", const char *pchName, int32_t *pData", ["int8_t _ret", "const char *pchName", "int32_t *pData"]),
    ("GetNumber_2", "int8_t", ", const char *pchName, float fData", ["int8_t _ret", "const char *pchName", "float fData"]),
    ("GetName", "const char *", ", uint64_t id", ["struct u_buffer _ret", "uint64_t id"]),
    ("GetDetails", "int8_t", ", uint64_t id, char **ppchName", ["struct u_buffer _str", "int8_t _ret", "uint64_t id", "char **ppchName"]),
    ("Listen", "void", ", void (*W_CDECL pFunc)(int32_t, char)", ["void (*W_CDECL pFunc)(int32_t, char)"]),
    ("Odd", "void", ", Large_t large", ["Large_t large"]),
]


def proton(tmp_path):
    sdk = tmp_path / "steamworks_sdk_160"
    sdk.mkdir()
    (sdk / "isteamthing.h").write_text(HEADER % ("STEAM_", "STEAM_"))
    name = "ISteamThing_SteamThing002"
    text, structures = "", ""
    for method, gives, arguments, fields in FUNCTIONS:
        text += "%s __thiscall win%s_%s(struct w_iface *_this%s)\n{\n}\n" % (gives, name, method, arguments)
        structures += "struct %s_%s_params\n{\n    struct u_iface u_iface;\n%s};\n" % (name, method, "".join("    %s;\n" % f for f in fields))
    order = ["GetID", "GetNumber_2", "GetNumber", "GetName", "GetDetails", "Listen", "Odd"]  # Visual C++ turns overloads round
    text += "    __ASM_VTABLE(win%s,\n%s    );\n" % (name, "".join("        VTABLE_ADD_FUNC(win%s_%s)\n" % (name, m) for m in order))
    (tmp_path / "winISteamThing.c").write_text(text)
    (tmp_path / "unixlib_generated.h").write_text(structures)
    return str(tmp_path)


def test_each_function_has_the_name_and_the_structure_that_it_needs(tmp_path):
    functions, versions = steam_table.make(proton(tmp_path))
    assert [v[:2] for v in versions] == [("ISteamThing", "SteamThing002")]
    names = {n: k for k, n in functions.items()}
    got = {names[n]: (method, kind) for n, method, kind in versions[0][2]}
    assert got == {
        "SteamAPI_ISteamThing_GetID": ("GetID", "B"),  # 8 bytes through a pointer
        "SteamAPI_ISteamThing_GetNumberInt": ("GetNumber", "188"),
        "SteamAPI_ISteamThing_GetNumberFloat": ("GetNumber_2", "18f"),
        "SteamAPI_ISteamThing_GetName": ("GetName", "s8"),
        "SteamAPI_ISteamThing_GetDetails": ("GetDetails", "18o"),
        "SteamAPI_ISteamThing_Listen": ("Listen", "v8"),
        "SteamAPI_ISteamThing_Odd": ("Odd", None),  # a structure by value: said in the log, not called
    }


def test_what_is_written_is_a_function_for_each_name(tmp_path):
    out = str(tmp_path / "table")
    made = steam_table.make(proton(tmp_path))
    steam_table.write(*made, out)
    with open(out + ".S") as f:
        calls = f.read()
    assert dict((n, int(i)) for n, i in re.findall(r"^(\w+):\n\tmov w17, #(\d+)\n\tb steam_call$", calls, re.M)) == made[0]
    assert all('" -export:%s"' % n in calls for n in made[0])
    with open(out + ".h") as f:
        table = f.read()
    assert "enum { FUNCTIONS = %d };" % (len(made[0]) + 1) in table and '"Odd", 0}' in table and '{"ISteamThing", "SteamThing002", methods_0, 7}' in table


def test_a_structure_with_more_than_its_arguments_is_left_alone():
    assert steam_table.kind([("uint64_t", "id")], [("struct u_iface ", "u_iface"), ("int8_t ", "_ret"), ("uint64_t ", "id"), ("int32_t ", "more")]) is None
