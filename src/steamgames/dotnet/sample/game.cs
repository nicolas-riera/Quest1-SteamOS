// A small XNA 4 game of our own, and what such a game leans on beside XNA: a native library, callbacks from it, structures given to it, Windows Forms' window
// handle, the registry, its .config, a backslash in a path. What it finds goes to log.txt, the picture to shot.png.
using System;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;

static class Native {
	public delegate int Back(int v);

	[StructLayout(LayoutKind.Sequential, Pack = 8)]
	public struct Info {
		public byte a;
		public ulong id;
		public int n;
		public IntPtr name;
	}

	[DllImport("q1demo", CallingConvention = CallingConvention.Cdecl)] public static extern int demo_arch();
	[DllImport("q1demo", CallingConvention = CallingConvention.Cdecl)] public static extern int demo_call(Back b, int v);
	[DllImport("q1demo", CallingConvention = CallingConvention.Cdecl)] public static extern void demo_fill(ref Info i);
	[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
	[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr CallWindowProc(IntPtr p, IntPtr h, int m, IntPtr w, IntPtr l);
	[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int SetWindowLong(IntPtr h, int i, int v);
	[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr h, int m, IntPtr w, IntPtr l);
}

// Pointers in an int, right in an x86 program only: Terraria's Windows build reads its text input this way (tModLoader's public patches show the lines)
class Hook {
	delegate IntPtr Procedure(IntPtr h, int m, IntPtr w, IntPtr l);
	readonly Procedure mine;
	readonly int before;
	public int Seen;

	public Hook(IntPtr window) {
		mine = Got;
		before = Native.SetWindowLong(window, -4, (int)Marshal.GetFunctionPointerForDelegate((Delegate)mine));
		if (before == 0) throw new InvalidOperationException("SetWindowLong failed");
		Native.SendMessage(window, 0x400 + 77, IntPtr.Zero, IntPtr.Zero);
	}

	IntPtr Got(IntPtr h, int m, IntPtr w, IntPtr l) {
		Seen++;
		return Native.CallWindowProc((IntPtr)before, h, m, w, l);
	}
}

class DemoGame : Game {
	const int W = 640, H = 360;
	readonly GraphicsDeviceManager graphics;
	readonly StreamWriter log;
	readonly Stopwatch watch = Stopwatch.StartNew();
	readonly Vector2[] at = new Vector2[400], speed = new Vector2[400];
	readonly VertexPositionColor[] triangle = {
		new VertexPositionColor(new Vector3(0, 80, 0), Color.Red), new VertexPositionColor(new Vector3(70, -40, 0), Color.White),
		new VertexPositionColor(new Vector3(-70, -40, 0), Color.Red),
	};
	SpriteBatch batch;
	Texture2D brick, dot;
	RenderTarget2D target;
	BasicEffect effect;
	Hook hook;
	int frame;

	public DemoGame(StreamWriter to) {
		log = to;
		graphics = new GraphicsDeviceManager(this);
		graphics.PreferredBackBufferWidth = W;
		graphics.PreferredBackBufferHeight = H;
		graphics.GraphicsProfile = GraphicsProfile.HiDef;
		graphics.SynchronizeWithVerticalRetrace = false;
		IsFixedTimeStep = false;
		Content.RootDirectory = "Content";
	}

	protected override void LoadContent() {
		batch = new SpriteBatch(GraphicsDevice);
		brick = Content.Load<Texture2D>("sub\\brick");
		log.WriteLine("content: " + brick.Width + "x" + brick.Height);
		dot = new Texture2D(GraphicsDevice, 4, 4);
		var white = new Color[16];
		for (int i = 0; i < 16; i++) white[i] = Color.White;
		dot.SetData(white);
		target = new RenderTarget2D(GraphicsDevice, W, H);
		effect = new BasicEffect(GraphicsDevice);
		effect.VertexColorEnabled = true;
		effect.Projection = Matrix.CreateOrthographic(W, H, -1, 1);
		var r = new Random(1);
		for (int i = 0; i < at.Length; i++) {
			at[i] = new Vector2(r.Next(W), r.Next(H));
			speed[i] = Vector2.Normalize(new Vector2((float)r.NextDouble() - .5f, (float)r.NextDouble() - .5f));
		}
		var title = new StringBuilder(99);
		Window.Title = "Demo";
		Native.GetWindowText(Window.Handle, title, 99);
		log.WriteLine("window: " + title + ", graphics: " + GraphicsDevice.Adapter.Description + " " + GraphicsDevice.GraphicsProfile);
		hook = new Hook(Window.Handle);
	}

	protected override void Update(GameTime t) {
		for (int i = 0; i < at.Length; i++) at[i] = at[i] + speed[i] * 1.5f;
	}

	protected override void Draw(GameTime t) {
		GraphicsDevice.SetRenderTarget(target);
		GraphicsDevice.Clear(Color.CornflowerBlue);
		batch.Begin(SpriteSortMode.Deferred, BlendState.AlphaBlend);
		for (int y = 0; y < 3; y++)
			for (int x = 0; x < W / 32; x++) batch.Draw(brick, new Vector2(x * 32, 264 + y * 32), Color.White);
		for (int i = 0; i < at.Length; i++) batch.Draw(dot, at[i], Color.White);
		batch.End();
		effect.World = Matrix.CreateRotationZ(frame * .05f);
		effect.CurrentTechnique.Passes[0].Apply();
		GraphicsDevice.DrawUserPrimitives(PrimitiveType.TriangleList, triangle, 0, 1);
		GraphicsDevice.SetRenderTarget(null);
		batch.Begin(SpriteSortMode.Deferred, BlendState.AlphaBlend);
		batch.Draw(target, new Rectangle(0, 0, W, H), Color.White);
		batch.End();
		if (++frame < 30) return;
		using (var f = File.Create(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "shot.png"))) target.SaveAsPng(f, W, H);
		log.WriteLine("messages through the hook: " + (hook.Seen > 0 ? "yes" : "none"));
		log.WriteLine("30 pictures, " + watch.ElapsedMilliseconds + " ms");
		Exit();
	}
}

static class Program {
	static void Tell(StreamWriter log, string[] a) {
		PortableExecutableKinds kind;
		ImageFileMachine machine;
		typeof(Program).Module.GetPEKind(out kind, out machine);
		log.WriteLine("this exe: " + kind + " " + machine + "; here: " + IntPtr.Size * 8 + " bits, " + Environment.GetEnvironmentVariable("PROCESSOR_ARCHITECTURE") +
			", CLR " + Environment.Version);
		log.WriteLine("entry: " + Path.GetFileName(Assembly.GetEntryAssembly().Location) + ", base: " + AppDomain.CurrentDomain.BaseDirectory + ", arguments: " +
			string.Join("|", a) + ", setting: " + System.Configuration.ConfigurationManager.AppSettings["q"]);
		try {
			var i = new Native.Info();
			Native.demo_fill(ref i);
			log.WriteLine("native library: machine " + Native.demo_arch().ToString("x") + ", callback " + Native.demo_call(v => v * 2, 21) + ", structure " + i.a + " " +
				i.id + " " + i.n + " " + Marshal.PtrToStringAnsi(i.name));
		} catch (Exception e) {
			log.WriteLine("native library: " + e.GetType().Name + " " + e.Message);
		}
		log.WriteLine("registry: " + Microsoft.Win32.Registry.LocalMachine.OpenSubKey("Software\\Microsoft\\Windows NT\\CurrentVersion").GetValue("ProductName"));
	}

	[STAThread]
	static int Main(string[] a) {
		using (var log = new StreamWriter(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "log.txt"))) {
			log.AutoFlush = true;
			try {
				Tell(log, a);
				if (a.Length > 1 && a[0] == "bench") return Bench.Run(log, a);
				using (var game = new DemoGame(log)) game.Run();
				log.WriteLine("ended");
				return 7;
			} catch (Exception e) {
				log.WriteLine(e);
				return 1;
			}
		}
	}
}
