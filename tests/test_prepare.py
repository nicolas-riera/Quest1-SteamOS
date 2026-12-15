"""installer/prepare.py: the parser of Valve's KeyValues text (the Steam client's manifest)."""
import prepare


def test_vdf_nested():
    text = '"win" { "version" "123" "pkg" { "file" "a.zip" "size" "10" } "empty" { } }'
    assert prepare.vdf(text) == {"win": {"version": "123", "pkg": {"file": "a.zip", "size": "10"}, "empty": {}}}


def test_vdf_escaped_quotes():
    assert prepare.vdf(r'"k" "a \"b\" c"') == {"k": r'a \"b\" c'}
