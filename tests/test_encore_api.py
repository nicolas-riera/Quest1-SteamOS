"""tools/encore_api.py: what Venture's Java half lacks of Android's public API (docs/quest-games.md)."""
import importlib.util
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("encore_api", ROOT / "tools/encore_api.py")
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)

API = """// Signature format: 2.0
package android.view {

  public class View implements android.graphics.drawable.Drawable.Callback {
    ctor public View(android.content.Context);
    method @RequiresPermission(value="a.b", apis="..22") public final void setSaveFromParentEnabled(boolean);
    method @NonNull public final <T extends android.view.View> T find(@IdRes int, java.util.List<java.lang.String>...) throws java.io.IOException;
    method public static long[] all(String, android.view.View.OnClickListener);
    method public void unknown(android.view.Nowhere);
    method public String toString();
    method public boolean above(int);
    field public static final int VISIBLE = 0; // 0x0
    field @NonNull public static final java.util.List<java.lang.String> CREATOR;
  }

  public static interface View.OnClickListener {
    method public void onClick(android.view.View);
  }

  public class Box<K, V extends android.view.View> extends android.view.View {
    method public K put(K, V, float);
    method public boolean above(int);
  }

  public class Nowhere<T> extends android.view.View {
    ctor public Nowhere(@IdRes int, T...);
    method public void gone();
    method public void shown(android.icu.text.Shown);
  }

  public enum Mode {
    method public static android.view.Mode valueOf(String);
    enum_constant public static final android.view.Mode ONLY;
  }

}

package android.opengl {

  public class GLES20 {
    method public static void glClear(int);
  }

}
""".splitlines()


def test_what_a_class_lacks_is_told_in_the_words_of_a_class_file():
    api = m.read_api(API)
    assert set(api) == {"android/view/View", "android/view/View$OnClickListener", "android/view/Box", "android/view/Nowhere", "android/view/Mode",
                        "android/opengl/GLES20"}
    jar = {"android/view/View": (["java/lang/Object"], {("above", "(I)Z")}), "android/view/View$OnClickListener": (["java/lang/Object"], set()),
           "android/view/Box": (["android/view/View"], set()), "android/opengl/GLES20": (["java/lang/Object"], set())}
    told = {c: [(n + d, "static" in w) for n, d, w in more] for c, more in m.lacking(api, jar).items()}
    assert told == {
        "android/view/Box": [("put(Ljava/lang/Object;Landroid/view/View;F)Ljava/lang/Object;", False)],
        "android/view/Mode": [("ONLYLandroid/view/Mode;", True), ("valueOf(Ljava/lang/String;)Landroid/view/Mode;", True)],
        "android/view/Nowhere": [("<init>(I[Ljava/lang/Object;)V", False), ("gone()V", False)],  # not there: all that is its own
        "android/view/View": [
            ("CREATORLjava/util/List;", True), ("all(Ljava/lang/String;Landroid/view/View$OnClickListener;)[J", True),
            ("find(I[Ljava/util/List;)Landroid/view/View;", False), ("setSaveFromParentEnabled(Z)V", False), ("unknown(Landroid/view/Nowhere;)V", False)],
        "android/view/View$OnClickListener": [("onClick(Landroid/view/View;)V", False)]}
    assert api["android/view/Mode"][0] == ["java/lang/Enum"] and api["android/view/View"][0] == ["java/lang/Object", "android/graphics/drawable/Drawable$Callback"]
    jar["android/view/View"][0].append("com/venture/Unknown")  # it may have them
    assert not {"android/view/View", "android/view/Box"} & set(m.lacking(api, jar))


def test_the_list_in_the_repository_is_one_that_the_setup_reads():
    setup = m.setup()
    setup.LIB = str(ROOT / "src/encore")
    api = setup.missing()
    more, view = api["android/view/View"]
    assert more == [] and ("setSaveFromParentEnabled", "(Z)V", "") in view
    assert ("getDefaultFeatures", "(Landroid/content/Context;)I", "+") in api["android/view/Window"][1]
    more, animations = api["android/view/animation/AnimationSet"]  # one that is not there at all
    assert more == ["class", "android/view/animation/Animation"] and ("<init>", "(Z)V", "") in animations
    text = (ROOT / "src/encore" / setup.API).read_text(encoding="ascii")
    assert "Venture %s." % setup.VERSION in text.splitlines()[0]  # to be made again with each version
    assert sum(len(members) for _, members in api.values()) == sum(line.startswith(" ") for line in text.splitlines()) > 10000
