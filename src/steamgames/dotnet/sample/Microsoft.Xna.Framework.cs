// Signatures alone, for the compiler: which of Microsoft's XNA 4 assemblies a game refers to for each type. Wine-Mono's FNA is what runs.
using System; using System.IO; using Microsoft.Xna.Framework.Content;
[assembly: System.Reflection.AssemblyVersion("4.0.0.0")]
namespace Microsoft.Xna.Framework {
 public struct Vector2 { public float X, Y; public Vector2(float x, float y){X=x;Y=y;} public static Vector2 operator +(Vector2 a, Vector2 b){return a;} public static Vector2 operator *(Vector2 a, float b){return a;} public static Vector2 Normalize(Vector2 a){return a;} }
 public struct Vector3 { public float X, Y, Z; public Vector3(float x, float y, float z){X=x;Y=y;Z=z;} }
 public struct Matrix { public static Matrix Identity { get { return new Matrix(); } } public static Matrix CreateRotationZ(float a){return new Matrix();} public static Matrix CreateOrthographic(float w,float h,float n,float f){return new Matrix();} }
 public struct Color { uint p; public Color(int r,int g,int b,int a){p=0;} public static Color CornflowerBlue { get{return new Color();} } public static Color White { get{return new Color();} } public static Color Red { get{return new Color();} } public byte R { get{return 0;} set{} } public byte G { get{return 0;} set{} } public byte B { get{return 0;} set{} } }
 public struct Rectangle { public int X, Y, Width, Height; public Rectangle(int x,int y,int w,int h){X=x;Y=y;Width=w;Height=h;} public bool Intersects(Rectangle r){return false;} }
}
namespace Microsoft.Xna.Framework.Content {
 public class ContentManager { public string RootDirectory { get{return null;} set{} } public virtual T Load<T>(string n){return default(T);} }
}
