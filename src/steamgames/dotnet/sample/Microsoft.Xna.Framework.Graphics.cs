// Signatures alone, for the compiler: which of Microsoft's XNA 4 assemblies a game refers to for each type. Wine-Mono's FNA is what runs.
using System; using System.IO; using Microsoft.Xna.Framework; using Microsoft.Xna.Framework.Graphics;
[assembly: System.Reflection.AssemblyVersion("4.0.0.0")]
namespace Microsoft.Xna.Framework.Graphics {
 public enum PrimitiveType { TriangleList, TriangleStrip, LineList, LineStrip } public enum SpriteSortMode { Deferred, Immediate, Texture, BackToFront, FrontToBack } public enum GraphicsProfile { Reach, HiDef }
 public class GraphicsResource : IDisposable { public void Dispose(){} } public class BlendState : GraphicsResource { public static readonly BlendState AlphaBlend, Additive; }
 public class Texture : GraphicsResource {}
 public class Texture2D : Texture { public Texture2D(GraphicsDevice d,int w,int h){} public int Width { get{return 0;} } public int Height { get{return 0;} } public void SetData<T>(T[] d) where T: struct {} public void GetData<T>(T[] d) where T: struct {} public void SaveAsPng(Stream s,int w,int h){} }
 public class RenderTarget2D : Texture2D { public RenderTarget2D(GraphicsDevice d,int w,int h):base(d,w,h){} }
 public class GraphicsAdapter { public string Description { get{return null;} } }
 public class GraphicsDevice { public GraphicsAdapter Adapter { get{return null;} } public GraphicsProfile GraphicsProfile { get{return 0;} } public void Clear(Color c){} public void SetRenderTarget(RenderTarget2D t){} public void DrawUserPrimitives<T>(PrimitiveType t,T[] v,int o,int n) where T: struct, IVertexType {} }
 public interface IVertexType { VertexDeclaration VertexDeclaration { get; } } public class VertexDeclaration : GraphicsResource {}
 public struct VertexPositionColor : IVertexType { public Vector3 Position; public Color Color; public VertexPositionColor(Vector3 p, Color c){Position=p;Color=c;} VertexDeclaration IVertexType.VertexDeclaration { get{return null;} } }
 public class EffectPass { public void Apply(){} } public class EffectPassCollection { public EffectPass this[int i]{ get{return null;} } }
 public class EffectTechnique { public EffectPassCollection Passes { get{return null;} } }
 public class Effect : GraphicsResource { public EffectTechnique CurrentTechnique { get{return null;} set{} } }
 public class BasicEffect : Effect { public BasicEffect(GraphicsDevice d){} public bool VertexColorEnabled { get{return false;} set{} } public Matrix World { get{return new Matrix();} set{} } public Matrix Projection { get{return new Matrix();} set{} } }
 public class SpriteBatch : GraphicsResource { public SpriteBatch(GraphicsDevice d){} public void Begin(SpriteSortMode m, BlendState b){} public void Draw(Texture2D t, Vector2 p, Color c){} public void Draw(Texture2D t, Rectangle p, Color c){} public void End(){} }
}
