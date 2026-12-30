// The kind of work the main thread of a 2D XNA game does, without drawing: things that move and collide, light, vertices of tiles, collections and strings.
// The world, the numbers and the code are ours. A round is one of each.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Text;

static class Bench {
	class Tile {
		public ushort type;
		public byte wall, liquid;
		public bool Active() { return type != 0; }
	}

	abstract class Entity {
		public float x, y, vx, vy;
		public int w = 16, h = 24;
		public abstract void Think(int t);
	}

	class Walker : Entity {
		public override void Think(int t) {
			vx = vx * .98f + (float)Math.Sin(t * .01 + x) * .3f;
			vy = Math.Min(vy + .4f, 10f);
		}
	}

	class Flyer : Entity {
		public override void Think(int t) {
			float dx = 3200 - x, dy = 1600 - y, d = (float)Math.Sqrt(dx * dx + dy * dy) + 1;
			vx += dx / d * .2f;
			vy += dy / d * .2f;
			float speed = (float)Math.Sqrt(vx * vx + vy * vy);
			if (speed > 8) { vx *= 8 / speed; vy *= 8 / speed; }
		}
	}

	struct Vertex {
		public float x, y, z;
		public uint color;
		public float u, v;
	}

	const int W = 420, H = 240;
	static Tile[,] world = new Tile[W, H];
	static float[,,] light = new float[W, H, 3];
	static List<Entity> all = new List<Entity>();
	static Vertex[] vertices = new Vertex[4 * 8192];

	static void Setup() {
		var r = new Random(7);
		for (int x = 0; x < W; x++)
			for (int y = 0; y < H; y++)
				world[x, y] = new Tile { type = (ushort)(y > 120 + 20 * Math.Sin(x * .05) ? r.Next(1, 90) : 0), wall = (byte)r.Next(40), liquid = (byte)(r.Next(9) == 0 ? 255 : 0) };
		for (int i = 0; i < 200; i++) {
			Entity e = i % 2 == 0 ? (Entity)new Walker() : new Flyer();
			e.x = r.Next(W * 16);
			e.y = r.Next(1000);
			all.Add(e);
		}
	}

	static bool Solid(float x, float y, int w, int h) {
		int x0 = Math.Max(0, (int)(x / 16)), x1 = Math.Min(W - 1, (int)((x + w) / 16));
		int y0 = Math.Max(0, (int)(y / 16)), y1 = Math.Min(H - 1, (int)((y + h) / 16));
		for (int i = x0; i <= x1; i++)
			for (int j = y0; j <= y1; j++)
				if (world[i, j] != null && world[i, j].Active())
					return true;
		return false;
	}

	static double Entities(int t) {
		double sum = 0;
		foreach (var e in all) {
			e.Think(t);
			if (Solid(e.x + e.vx, e.y, e.w, e.h)) e.vx = -e.vx * .5f;
			if (Solid(e.x, e.y + e.vy, e.w, e.h)) e.vy = 0;
			e.x += e.vx;
			e.y += e.vy;
			if (e.x < 0 || e.x > W * 16) e.vx = -e.vx;
			sum += e.x + e.y;
		}
		return sum;
	}

	static double Light(int t) {
		double sum = 0;
		for (int c = 0; c < 3; c++)
			for (int y = 0; y < H; y++) {
				float l = 0;
				for (int x = 0; x < W; x++) {
					var q = world[x, y];
					if (!q.Active()) l = Math.Max(l, .8f + c * .05f);
					if (light[x, y, c] < l) light[x, y, c] = l;
					else l = light[x, y, c];
					l *= q.Active() ? .91f : q.liquid > 0 ? .95f : .99f;
				}
				sum += l;
			}
		return sum;
	}

	static double Tiles(int t) {
		int n = 0;
		for (int x = 20; x < 140; x++)
			for (int y = 90; y < 158; y++) {
				var q = world[x, y];
				if (!q.Active() && q.wall == 0) continue;
				float bright = (light[x, y, 0] + light[x, y, 1] + light[x, y, 2]) / 3f;
				uint color = (uint)(byte)(255 * bright) * 0x10101u | 0xff000000u;
				for (int k = 0; k < 4; k++) {
					int i = n * 4 + k;
					vertices[i].x = x * 16 - t % 16 + (k & 1) * 16;
					vertices[i].y = y * 16 + (k >> 1) * 16;
					vertices[i].z = 0;
					vertices[i].color = color;
					vertices[i].u = (q.type % 16 + (k & 1)) / 16f;
					vertices[i].v = (q.type / 16 + (k >> 1)) / 16f;
				}
				n++;
			}
		return n + vertices[100].x;
	}

	static double Things(int t) {
		var lists = new Dictionary<int, List<int>>();
		for (int i = 0; i < 2000; i++) {
			List<int> l;
			if (!lists.TryGetValue(i % 97, out l)) lists[i % 97] = l = new List<int>();
			l.Add(i ^ t);
		}
		double sum = 0;
		foreach (var p in lists) {
			p.Value.Sort();
			sum += p.Value[0];
		}
		var text = new StringBuilder();
		for (int i = 0; i < 200; i++) text.Append("Item ").Append(i).Append(": ").Append((i * 1.5f).ToString("0.0"));
		return sum + text.Length;
	}

	// bench ROUNDS [0 to 3: that part alone]
	public static int Run(StreamWriter log, string[] a) {
		Setup();
		int rounds = int.Parse(a[1]);
		Func<int, double>[] parts = { Entities, Light, Tiles, Things };
		if (a.Length > 2) parts = new[] { parts[int.Parse(a[2])] };
		double sum = 0;
		var each = new double[parts.Length];
		for (int i = 0; i < 20; i++) // not timed: Mono makes the code
			foreach (var part in parts) sum += part(i);
		var w = Stopwatch.StartNew();
		for (int i = 0; i < rounds; i++)
			for (int k = 0; k < parts.Length; k++) {
				double from = w.Elapsed.TotalMilliseconds;
				sum += parts[k](i);
				each[k] += w.Elapsed.TotalMilliseconds - from;
			}
		log.WriteLine("bench: " + rounds + " rounds, ms each: " + (w.Elapsed.TotalMilliseconds / rounds).ToString("0.00") + " = " +
			string.Join(" ", Array.ConvertAll(each, e => (e / rounds).ToString("0.00"))) + " (entities light tiles things), sum " + sum.ToString("R"));
		return 0;
	}
}
