// vk13_spirv.h: SPIR-V of Vulkan 1.2 and 1.3 (1.4 to 1.6) rewritten for a driver that reads 1.3 at most.
//
// What it rewrites, each to something that means the same in SPIR-V 1.3:
//  - the version, and the entry points' lists (1.4 lists every global, 1.3 inputs and outputs only);
//  - OpTerminateInvocation to OpKill (the same meaning in Vulkan: the invocation ends, helper or not);
//  - LocalSizeId to LocalSize, or to a WorkgroupSize constant when a size is a specialization constant;
//  - OpSelect of vectors by one bool (1.4) to a bool vector;
//  - non-semantic instructions (debug printf, debug information): dropped, by definition without effect;
//  - Workgroup variables that start at zero: stored at the entry point's start, then a barrier;
//  - loop hints and decorations of 1.4: dropped.
// Anything else that 1.3 lacks makes q1spv_lower() fail with its name: a wrong shader is worse than none.
//
// No Vulkan here: tests/test_vk13.py compiles it into a small program and checks its output with spirv-val.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct q1spv
{
	const uint32_t *in;
	uint32_t n, bound;
	uint32_t *out;
	uint32_t on, ocap;
	bool oom;
	uint8_t *flags;     //!< per id
	uint32_t *type_of;  //!< per id: the type of the value it names
	uint32_t *def;      //!< per id: where it is defined (types and constants), 0: not seen
	const char *error;
};

enum
{
	Q1S_INOUT = 1,   // a variable of the Input or Output class
	Q1S_LOCAL = 2,   // a variable of the Function or Private class
	Q1S_DROPPED = 4, // its definition goes away
	Q1S_NSSET = 8,   // a non-semantic instruction set
	Q1S_ZERO = 16,   // a Workgroup variable with an initializer
	Q1S_TYPE = 32,
};

static void q1s_put(struct q1spv *s, const uint32_t *w, uint32_t n)
{
	if (s->on + n > s->ocap) {
		uint32_t cap = (s->on + n) * 2 + 256;
		uint32_t *p = (uint32_t *)realloc(s->out, cap * 4u);
		if (!p) {
			s->oom = true;
			return;
		}
		s->out = p;
		s->ocap = cap;
	}
	memcpy(s->out + s->on, w, n * 4u);
	s->on += n;
}
static void q1s_op(struct q1spv *s, uint32_t op, uint32_t n, const uint32_t *args)
{
	uint32_t h = (n + 1) << 16 | op;
	q1s_put(s, &h, 1);
	q1s_put(s, args, n);
}
#define Q1S_OP(s, op, ...)                                                                                             \
	do {                                                                                                           \
		const uint32_t a_[] = {__VA_ARGS__};                                                                   \
		q1s_op(s, op, sizeof(a_) / 4, a_);                                                                     \
	} while (0)

//! Words a literal string takes, 0 when it does not end inside `max` words.
static uint32_t q1s_strwords(const uint32_t *w, uint32_t max)
{
	for (uint32_t i = 0; i < max; i++)
		for (int b = 0; b < 4; b++)
			if (!(w[i] >> (8 * b) & 255))
				return i + 1;
	return 0;
}

static bool q1s_is_type(uint32_t op) { return op >= 19 && op <= 38; }
static bool q1s_is_const(uint32_t op) { return (op >= 41 && op <= 46) || (op >= 48 && op <= 52); }

//! What the new version needs to have at hand in the types' section, made when the module lacks it.
struct q1s_ids
{
	uint32_t boolean, uint32, bvec[5], uvec3, c_workgroup, c_semantics;
};

//! The extension a capability of SPIR-V 1.4 or 1.5 comes from: a 1.3 module has to name it.
static const char *q1s_cap_extension(uint32_t cap)
{
	if (cap >= 4448 && cap <= 4450)
		return "SPV_KHR_8bit_storage";
	if (cap >= 4464 && cap <= 4468)
		return "SPV_KHR_float_controls";
	if (cap >= 5301 && cap <= 5312)
		return "SPV_EXT_descriptor_indexing";
	if (cap == 5345 || cap == 5346)
		return "SPV_KHR_vulkan_memory_model";
	if (cap == 5347)
		return "SPV_KHR_physical_storage_buffer";
	if (cap == 5379)
		return "SPV_EXT_demote_to_helper_invocation";
	return NULL;
}

//! After the capabilities: the extensions they need, those the module does not name itself.
static void q1s_put_extensions(struct q1spv *s)
{
	const char *done[8];
	uint32_t ndone = 0;
	for (uint32_t i = 5; i < s->n && (s->in[i] & 0xffff) == 17; i += s->in[i] >> 16) {
		const char *e = q1s_cap_extension(s->in[i + 1]);
		bool have = !e;
		for (uint32_t k = 0; k < ndone && !have; k++)
			have = !strcmp(done[k], e);
		for (uint32_t j = i; j < s->n && !have; j += s->in[j] >> 16)
			have = (s->in[j] & 0xffff) == 10 && !strcmp((const char *)(s->in + j + 1), e);
		if (have || ndone == 8)
			continue;
		done[ndone++] = e;
		uint32_t w[12] = {0};
		memcpy(w, e, strlen(e));
		q1s_op(s, 10, (uint32_t)strlen(e) / 4 + 1, w);
	}
}

static uint32_t q1s_find_type(struct q1spv *s, uint32_t op, uint32_t a, uint32_t b, uint32_t wc)
{
	for (uint32_t i = 5; i < s->n; i += s->in[i] >> 16)
		if ((s->in[i] & 0xffff) == op && s->in[i] >> 16 == wc && (wc < 3 || s->in[i + 2] == a) &&
		    (wc < 4 || s->in[i + 3] == b))
			return s->in[i + 1];
	return 0;
}

/*!
 * Rewrite `in` (n words). `demote`: the driver has VK_EXT_shader_demote_to_helper_invocation, those instructions go through as
 * they are. Returns 0 when nothing had to change, 1 with *out (to be freed) and *on set, -1 with *error set
 * when the module needs something that cannot be rewritten or is not valid.
 */
static int q1spv_lower(const uint32_t *in, uint32_t n, bool demote, uint32_t **out, uint32_t *on, const char **error)
{
	struct q1spv s = {0};
	*error = NULL;
	if (n < 5 || in[0] != 0x07230203 || in[3] == 0 || in[3] > 0x400000) {
		*error = "not SPIR-V";
		return -1;
	}
	s.in = in;
	s.n = n;
	s.bound = in[3];
	bool new_version = in[1] > 0x00010300, change = new_version, zero = false, need_bvec = false, size_spec = false;
	s.flags = (uint8_t *)calloc(s.bound, 1);
	s.type_of = (uint32_t *)calloc(s.bound, 4);
	s.def = (uint32_t *)calloc(s.bound, 4);
	if (!s.flags || !s.type_of || !s.def) {
		s.error = "out of memory";
		goto fail;
	}
#define ID(x) ((x) < s.bound ? (x) : 0)

	// --- first pass: what is there
	for (uint32_t i = 5; i < n;) {
		uint32_t wc = in[i] >> 16, op = in[i] & 0xffff;
		if (!wc || i + wc > n) {
			s.error = "cut short";
			goto fail;
		}
		if (q1s_is_type(op) && wc >= 2) {
			s.flags[ID(in[i + 1])] |= Q1S_TYPE;
			s.def[ID(in[i + 1])] = i;
		} else if (wc >= 3 && in[i + 1] < s.bound && (s.flags[in[i + 1]] & Q1S_TYPE) && in[i + 2] < s.bound &&
		           !s.type_of[in[i + 2]] && !(s.flags[in[i + 2]] & Q1S_TYPE)) {
			s.type_of[in[i + 2]] = in[i + 1];
			if (q1s_is_const(op))
				s.def[in[i + 2]] = i;
		}
		switch (op) {
		case 10: // OpExtension
		case 11: { // OpExtInstImport
			uint32_t at = op == 10 ? 1 : 2;
			if (!q1s_strwords(in + i + at, wc - at)) {
				s.error = "a string without an end";
				goto fail;
			}
			const char *name = (const char *)(in + i + at);
			if (op == 10)
				change |= !strcmp(name, "SPV_KHR_terminate_invocation") || !strcmp(name, "SPV_KHR_non_semantic_info");
			else if (!strncmp(name, "NonSemantic.", 12)) {
				s.flags[ID(in[i + 1])] |= Q1S_NSSET | Q1S_DROPPED;
				change = true;
			}
			break;
		}
		case 12: // OpExtInst
			if (wc >= 5 && (s.flags[ID(in[i + 3])] & Q1S_NSSET))
				s.flags[ID(in[i + 2])] |= Q1S_DROPPED;
			break;
		case 59: // OpVariable
			if (wc < 4)
				break;
			if (in[i + 3] == 1 || in[i + 3] == 3)
				s.flags[ID(in[i + 2])] |= Q1S_INOUT;
			if (in[i + 3] == 6 || in[i + 3] == 7)
				s.flags[ID(in[i + 2])] |= Q1S_LOCAL;
			if (in[i + 3] == 4 && wc > 4) {
				s.flags[ID(in[i + 2])] |= Q1S_ZERO;
				zero = change = true;
			}
			break;
		case 331: // OpExecutionModeId
			if (wc >= 3 && in[i + 2] == 38)
				change = true;
			break;
		case 4416: change = true; break; // OpTerminateInvocation
		case 169: // OpSelect
			if (wc == 6 && new_version) {
				uint32_t rt = ID(in[i + 1]), ct = s.type_of[ID(in[i + 3])];
				uint32_t rop = s.def[rt] ? in[s.def[rt]] & 0xffff : 0, cop = s.def[ct] ? in[s.def[ct]] & 0xffff : 0;
				if (rop == 23 && cop == 20)
					need_bvec = true;
				else if (rop == 28 || rop == 30 || rop == 24) {
					s.error = "OpSelect of an array, a structure or a matrix";
					goto fail;
				}
			}
			break;
		case 400: s.error = "OpCopyLogical"; goto fail;
		case 401:
		case 402:
		case 403: s.error = "comparison of pointers"; goto fail;
		case 5380:
		case 5381:
			if (demote)
				break;
			s.error = op == 5380 ? "OpDemoteToHelperInvocation" : "OpIsHelperInvocationEXT";
			goto fail;
		case 4450:
		case 4451:
		case 4452:
		case 4453:
		case 4454:
		case 4455: s.error = "integer dot product"; goto fail;
		case 63: // OpCopyMemory, with one set of memory operands for each side
			if (wc > 4) {
				uint32_t m = in[i + 3], used = 1 + !!(m & 2) + !!(m & 8) + !!(m & 16);
				if (wc > 3 + used) {
					s.error = "OpCopyMemory with two sets of memory operands";
					goto fail;
				}
			}
			break;
		default: break;
		}
		i += wc;
	}
	if (!change) {
		free(s.flags);
		free(s.type_of);
		free(s.def);
		return 0;
	}

	// --- the ids to add
	struct q1s_ids ids = {0};
	uint32_t next = s.bound;
	bool new_uint = false, new_uvec3 = false, new_bvec[5] = {false};
	uint32_t size_comp[3] = {0}, size_id = 0;
	for (uint32_t i = 5; i < n; i += in[i] >> 16)
		if ((in[i] & 0xffff) == 331 && in[i + 2] == 38 && in[i] >> 16 == 6)
			for (int k = 0; k < 3; k++) {
				uint32_t d = s.def[ID(in[i + 3 + k])];
				size_comp[k] = in[i + 3 + k];
				if (!d) {
					s.error = "LocalSizeId without its constants";
					goto fail;
				}
				size_spec |= (in[d] & 0xffff) != 43;
			}
	if (need_bvec) {
		ids.boolean = q1s_find_type(&s, 20, 0, 0, 2);
		for (uint32_t k = 2; k < 5; k++) {
			ids.bvec[k] = q1s_find_type(&s, 23, ids.boolean, k, 4);
			if (!ids.bvec[k]) {
				ids.bvec[k] = next++;
				new_bvec[k] = true;
			}
		}
	}
	if (zero || size_spec) {
		ids.uint32 = q1s_find_type(&s, 21, 32, 0, 4);
		if (!ids.uint32) {
			ids.uint32 = next++;
			new_uint = true;
		}
	}
	if (size_spec) {
		// the sizes' own type: a vector of anything else would not hold them
		uint32_t t = s.type_of[ID(size_comp[0])];
		ids.uvec3 = q1s_find_type(&s, 23, t, 3, 4);
		if (!ids.uvec3) {
			ids.uvec3 = next++;
			new_uvec3 = true;
		}
		size_id = next++;
	}
	if (zero) {
		ids.c_workgroup = next++;
		ids.c_semantics = next++;
	}

	// --- second pass: the new module
	uint32_t head[5] = {in[0], new_version ? 0x00010300 : in[1], in[2], 0, in[4]};
	q1s_put(&s, head, 5);
	bool in_types = false, after_caps = false, in_functions = false, entry = false, stored = false;
	for (uint32_t i = 5; i < n; i += in[i] >> 16) {
		uint32_t wc = in[i] >> 16, op = in[i] & 0xffff;
		const uint32_t *w = in + i;
		if (!after_caps && op != 17) {
			after_caps = true;
			if (new_version)
				q1s_put_extensions(&s);
		}
		if (!in_types && (q1s_is_type(op) || q1s_is_const(op) || op == 59 || op == 54)) {
			in_types = true; // the annotations end here
			if (size_spec)
				Q1S_OP(&s, 71, size_id, 11, 25); // OpDecorate BuiltIn WorkgroupSize
		}
		if (!in_functions && op == 54) {
			in_functions = true; // the types and constants end here
			if (new_uint)
				Q1S_OP(&s, 21, ids.uint32, 32, 0);
			for (uint32_t k = 2; k < 5; k++)
				if (new_bvec[k])
					Q1S_OP(&s, 23, ids.bvec[k], ids.boolean, k);
			if (new_uvec3)
				Q1S_OP(&s, 23, ids.uvec3, s.type_of[ID(size_comp[0])], 3);
			if (size_spec)
				Q1S_OP(&s, 51, ids.uvec3, size_id, size_comp[0], size_comp[1], size_comp[2]);
			if (zero) {
				Q1S_OP(&s, 43, ids.uint32, ids.c_workgroup, 2);
				Q1S_OP(&s, 43, ids.uint32, ids.c_semantics, 0x108); // AcquireRelease | WorkgroupMemory
			}
		}
		if (entry && !stored && op != 54 && op != 55 && op != 248 && op != 59 && op != 8 && op != 317) {
			stored = true; // after the entry point's first label and its variables
			for (uint32_t j = 5; j < n; j += in[j] >> 16)
				if ((in[j] & 0xffff) == 59 && in[j] >> 16 > 4 && in[j + 3] == 4)
					Q1S_OP(&s, 62, in[j + 2], in[j + 4]);
			Q1S_OP(&s, 224, ids.c_workgroup, ids.c_workgroup, ids.c_semantics);
		}
		switch (op) {
		case 5: // OpName
		case 6: // OpMemberName
		case 71: // OpDecorate
		case 332: { // OpDecorateId
			uint8_t f = s.flags[ID(w[1])];
			if (f & Q1S_DROPPED)
				continue;
			if ((op == 71 || op == 332) && wc >= 3 && (w[2] == 27 || (w[2] == 24 && (f & Q1S_LOCAL) && new_version)))
				continue; // UniformId, and NonWritable on a local variable
			break;
		}
		case 10:
			if (!strcmp((const char *)(w + 1), "SPV_KHR_terminate_invocation") ||
			    !strcmp((const char *)(w + 1), "SPV_KHR_non_semantic_info"))
				continue;
			break;
		case 11:
			if (s.flags[ID(w[1])] & Q1S_NSSET)
				continue;
			break;
		case 12:
			if (s.flags[ID(w[2])] & Q1S_DROPPED)
				continue;
			break;
		case 15: { // OpEntryPoint
			uint32_t sw = wc > 3 ? q1s_strwords(w + 3, wc - 3) : 0;
			if (!sw) {
				s.error = "an entry point without a name";
				goto fail;
			}
			if (!new_version)
				break;
			uint32_t at = s.on, keep = 3 + sw;
			q1s_put(&s, w, 3 + sw);
			for (uint32_t k = 3 + sw; k < wc; k++)
				if (s.flags[ID(w[k])] & Q1S_INOUT) {
					q1s_put(&s, w + k, 1);
					keep++;
				}
			if (!s.oom)
				s.out[at] = keep << 16 | 15;
			continue;
		}
		case 331:
			if (w[2] == 38 && wc == 6) {
				if (size_spec) // the constant decorated WorkgroupSize wins over the mode
					Q1S_OP(&s, 16, w[1], 17, 1, 1, 1);
				else
					Q1S_OP(&s, 16, w[1], 17, in[s.def[w[3]] + 3], in[s.def[w[4]] + 3], in[s.def[w[5]] + 3]);
				continue;
			}
			break;
		case 54: { // OpFunction
			entry = false;
			if (zero)
				for (uint32_t j = 5; j < i; j += in[j] >> 16)
					entry |= (in[j] & 0xffff) == 15 && in[j + 1] == 5 && in[j + 2] == w[2];
			stored = false;
			break;
		}
		case 59:
			if (wc > 4 && w[3] == 4) {
				Q1S_OP(&s, 59, w[1], w[2], w[3]);
				continue;
			}
			break;
		case 169: {
			uint32_t rt = ID(w[1]), ct = s.type_of[ID(w[3])];
			if (new_version && s.def[rt] && s.def[ct] && (in[s.def[rt]] & 0xffff) == 23 &&
			    (in[s.def[ct]] & 0xffff) == 20) {
				uint32_t k = in[s.def[rt] + 3], v = next++;
				if (k < 2 || k > 4) {
					s.error = "OpSelect of a long vector";
					goto fail;
				}
				uint32_t c[6] = {ids.bvec[k], v, w[3], w[3], w[3], w[3]};
				q1s_op(&s, 80, 2 + k, c); // OpCompositeConstruct
				Q1S_OP(&s, 169, w[1], w[2], v, w[4], w[5]);
				continue;
			}
			break;
		}
		case 246: // OpLoopMerge
			if (new_version && (w[3] & ~15u)) {
				if (w[3] & 8 && wc > 4)
					Q1S_OP(&s, 246, w[1], w[2], w[3] & 15, w[4]);
				else
					Q1S_OP(&s, 246, w[1], w[2], w[3] & 7);
				continue;
			}
			break;
		case 4416: q1s_op(&s, 252, 0, w); continue; // OpKill
		default: break;
		}
		q1s_put(&s, w, wc);
	}
	if (s.oom) {
		s.error = "out of memory";
		goto fail;
	}
	s.out[3] = next;
	free(s.flags);
	free(s.type_of);
	free(s.def);
	*out = s.out;
	*on = s.on;
	return 1;
fail:
	*error = s.error;
	free(s.flags);
	free(s.type_of);
	free(s.def);
	free(s.out);
	return -1;
#undef ID
}
