// Signatures alone, for the compiler: which of Microsoft's XNA 4 assemblies a game refers to for each type. Wine-Mono's FNA is what runs.
using System; using Microsoft.Xna.Framework; using Microsoft.Xna.Framework.Graphics; using Microsoft.Xna.Framework.Content;
[assembly: System.Reflection.AssemblyVersion("4.0.0.0")]
namespace Microsoft.Xna.Framework {
 public class GameTime { public TimeSpan TotalGameTime { get{return TimeSpan.Zero;} } }
 public class GameWindow { public IntPtr Handle { get{return IntPtr.Zero;} } public string Title { get{return null;} set{} } }
 public class Game : IDisposable { public ContentManager Content { get{return null;} set{} } public GraphicsDevice GraphicsDevice { get{return null;} } public GameWindow Window { get{return null;} } public bool IsFixedTimeStep { get{return false;} set{} } public void Dispose(){} public void Run(){} public void Exit(){} protected virtual void Initialize(){} protected virtual void LoadContent(){} protected virtual void Update(GameTime t){} protected virtual void Draw(GameTime t){} }
 public class GraphicsDeviceManager { public GraphicsDeviceManager(Game g){} public int PreferredBackBufferWidth { get{return 0;} set{} } public int PreferredBackBufferHeight { get{return 0;} set{} } public GraphicsProfile GraphicsProfile { get{return 0;} set{} } public bool SynchronizeWithVerticalRetrace { get{return false;} set{} } }
}
