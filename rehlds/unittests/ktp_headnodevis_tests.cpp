#include "precompiled.h"
#include "ktp_headnodevis.h"
#include "rehlds_tests_shared.h"
#include "cppunitlite/TestHarness.h"

// Synthetic world trees, checked against the engine's own CM_HeadnodeVisible.
// Solid leaves all point at leafs[0], the way compiled maps do.
struct ktp_hnv_world_t
{
	mnode_t *nodes;
	mleaf_t *leafs;
	int numnodes;
	int numleafs;		// non-solid leaves; leafs has numleafs + 1 slots
	int maxnodes;
	int nextleaf;
	int *slotOf;		// leaf creation order -> leafs[] slot, so numbering can disagree with walk order
	unsigned int rng;
	model_t model;
};

static unsigned int ktp_hnv_rand(unsigned int *s)
{
	*s = *s * 1103515245u + 12345u;
	return (*s >> 8) & 0xFFFFFF;
}

static mnode_t *ktp_hnv_gen(ktp_hnv_world_t *w, int depth)
{
	unsigned int r = ktp_hnv_rand(&w->rng) % 100;
	bool makeLeaf = depth == 0 || w->numnodes >= w->maxnodes || w->nextleaf >= w->numleafs || (depth < 9 && r < 12);

	if (makeLeaf)
	{
		if (w->nextleaf >= w->numleafs || ktp_hnv_rand(&w->rng) % 100 < 20)
			return (mnode_t *)&w->leafs[0];

		mleaf_t *leaf = &w->leafs[w->slotOf[w->nextleaf++]];
		leaf->contents = (ktp_hnv_rand(&w->rng) % 8 == 0) ? CONTENTS_WATER : CONTENTS_EMPTY;
		return (mnode_t *)leaf;
	}

	mnode_t *node = &w->nodes[w->numnodes++];
	node->contents = 0;
	node->children[0] = ktp_hnv_gen(w, depth - 1);
	node->children[1] = ktp_hnv_gen(w, depth - 1);
	return node;
}

static void ktp_hnv_build_world(ktp_hnv_world_t *w, unsigned int seed, int maxnodes, int numleafs, bool shuffled)
{
	Q_memset(w, 0, sizeof(*w));
	w->rng = seed;
	w->maxnodes = maxnodes;
	w->numleafs = numleafs;
	w->nodes = (mnode_t *)Mem_ZeroMalloc(maxnodes * sizeof(mnode_t));
	w->leafs = (mleaf_t *)Mem_ZeroMalloc((numleafs + 1) * sizeof(mleaf_t));
	w->slotOf = (int *)Mem_ZeroMalloc(numleafs * sizeof(int));

	for (int i = 0; i <= numleafs; i++)
		w->leafs[i].contents = CONTENTS_SOLID;

	for (int i = 0; i < numleafs; i++)
		w->slotOf[i] = i + 1;

	if (shuffled)
	{
		for (int i = numleafs - 1; i > 0; i--)
		{
			int j = ktp_hnv_rand(&w->rng) % (i + 1);
			int t = w->slotOf[i];
			w->slotOf[i] = w->slotOf[j];
			w->slotOf[j] = t;
		}
	}

	// node 0 must be a node, as the world root is
	w->nodes[0].contents = 0;
	w->numnodes = 1;
	w->nodes[0].children[0] = ktp_hnv_gen(w, 14);
	w->nodes[0].children[1] = ktp_hnv_gen(w, 14);

	w->model.nodes = w->nodes;
	w->model.numnodes = w->numnodes;
	w->model.leafs = w->leafs;
	w->model.numleafs = w->numleafs;
}

static void ktp_hnv_free_world(ktp_hnv_world_t *w)
{
	Mem_Free(w->nodes);
	Mem_Free(w->leafs);
	Mem_Free(w->slotOf);
}

static void *ktp_hnv_test_alloc(int size)
{
	return Mem_ZeroMalloc(size);
}

// Rows: empty, full, every single leaf alone (leaf 0, byte edges and the last
// leaf included), and random densities from one leaf in a thousand to half.
static int ktp_hnv_make_row(unsigned char *row, int rowBytes, int numleafs, int kind, unsigned int *rng)
{
	Q_memset(row, 0, rowBytes);

	if (kind == 0)
		return 0;

	if (kind == 1)
	{
		for (int l = 0; l < numleafs; l++)
			row[l >> 3] |= 1 << (l & 7);
		return 1;
	}

	if (kind < 2 + numleafs)
	{
		int l = kind - 2;
		row[l >> 3] |= 1 << (l & 7);
		return 1;
	}

	static const int perMille[] = { 1, 3, 10, 50, 200, 500 };
	int density = perMille[(kind - 2 - numleafs) % 6];
	for (int l = 0; l < numleafs; l++)
	{
		if ((int)(ktp_hnv_rand(rng) % 1000) < density)
			row[l >> 3] |= 1 << (l & 7);
	}
	return 1;
}

TEST(MaskMatchesTheWalkForEveryNodeAndRow, KtpHeadnodeVis, 60000)
{
	model_t *savedWorld = g_psv.worldmodel;
	long cases = 0, visibleCases = 0, mismatches = 0, unordered = 0;

	for (int seed = 1; seed <= 12; seed++)
	{
		bool shuffled = (seed % 3) == 0;
		int numleafs = 40 + seed * 37;		// row tails that end mid-byte and on a byte
		ktp_hnv_world_t w;
		ktp_hnv_build_world(&w, 0x9E3779B9u * seed, numleafs * 2, numleafs, shuffled);
		g_psv.worldmodel = &w.model;

		int rowBytes = (w.numleafs + 7) / 8;
		unsigned char *row = (unsigned char *)Mem_ZeroMalloc(rowBytes);
		int *scratch = (int *)Mem_ZeroMalloc(w.numleafs * sizeof(int));
		int numRows = 2 + w.numleafs + 6 * 4;
		unsigned int rng = 0x1234567u + seed;

		for (int head = 0; head < w.numnodes; head++)
		{
			ktp_hnv_mask_t m;
			KTP_HnvBuild(&m, &w.nodes[head], w.leafs, w.numleafs, scratch, ktp_hnv_test_alloc);
			CHECK("synthetic trees never need the fallback", !m.fallback);
			if (!m.ascending)
				unordered++;

			for (int kind = 0; kind < numRows; kind++)
			{
				ktp_hnv_make_row(row, rowBytes, w.numleafs, kind, &rng);

				int walkLeaf = -7, maskLeaf = -7;
				int walk = CM_HeadnodeVisible(&w.nodes[head], row, &walkLeaf) ? 1 : 0;
				int mask = KTP_HnvTest(&m, row, &maskLeaf);

				cases++;
				visibleCases += walk;
				if (walk != mask || walkLeaf != maskLeaf)
					mismatches++;
			}

			if (m.bits) Mem_Free(m.bits);
			if (m.order) Mem_Free(m.order);
		}

		Mem_Free(row);
		Mem_Free(scratch);
		ktp_hnv_free_world(&w);
	}

	g_psv.worldmodel = savedWorld;

	LONGS_EQUAL("mask and walk disagree", 0, mismatches);
	CHECK("cases ran", cases > 100000);
	CHECK("visible answers exercised", visibleCases > 1000);
	CHECK("hidden answers exercised", cases - visibleCases > 1000);
	CHECK("non-ascending numbering exercised", unordered > 100);
}

// SV_CheckVisibility with the cvar on and off, call by call: same return value
// and the same 48-slot cache left behind.
TEST(CheckVisibilityIsIdenticalOnAndOff, KtpHeadnodeVis, 60000)
{
	model_t *savedWorld = g_psv.worldmodel;
	float savedCvar = ktp_headnode_mask.value;
	long calls = 0, diffs = 0, twos = 0;

	for (int seed = 1; seed <= 6; seed++)
	{
		ktp_hnv_world_t w;
		ktp_hnv_build_world(&w, 0x85EBCA6Bu * seed, 1500, 700, (seed & 1) == 0);
		g_psv.worldmodel = &w.model;
		KTP_HeadnodeMaskReset();

		int rowBytes = (w.numleafs + 7) / 8;
		unsigned char *row = (unsigned char *)Mem_ZeroMalloc(rowBytes);
		unsigned int rng = 77u + seed;

		const int numEnts = 32;
		static edict_t off[32], on[32];
		for (int e = 0; e < numEnts; e++)
		{
			Q_memset(&off[e], 0, sizeof(edict_t));
			off[e].headnode = (e == 0) ? 0 : (int)(ktp_hnv_rand(&rng) % w.numnodes);
			off[e].num_leafs = 0;
			Q_memset(off[e].leafnums, -1, sizeof(off[e].leafnums));
			on[e] = off[e];
		}

		for (int step = 0; step < 4000; step++)
		{
			ktp_hnv_make_row(row, rowBytes, w.numleafs, 2 + w.numleafs + (int)(ktp_hnv_rand(&rng) % 6), &rng);
			int e = ktp_hnv_rand(&rng) % numEnts;

			ktp_headnode_mask.value = 0.0f;
			int a = SV_CheckVisibility(&off[e], row);
			ktp_headnode_mask.value = 1.0f;
			int b = SV_CheckVisibility(&on[e], row);

			calls++;
			if (a == 2)
				twos++;
			if (a != b || off[e].num_leafs != on[e].num_leafs
				|| Q_memcmp(off[e].leafnums, on[e].leafnums, sizeof(off[e].leafnums)) != 0)
				diffs++;
		}

		KTP_HeadnodeMaskReset();
		Mem_Free(row);
		ktp_hnv_free_world(&w);
	}

	ktp_headnode_mask.value = savedCvar;
	g_psv.worldmodel = savedWorld;

	LONGS_EQUAL("on and off disagree", 0, diffs);
	CHECK("walk path taken", twos > 500);
	CHECK("cache path taken", calls - twos > 500);
}

// A tree the mask cannot express keeps the walk instead of guessing.
TEST(UnrepresentableTreesFallBack, KtpHeadnodeVis, 1000)
{
	mleaf_t leafs[4];
	mnode_t nodes[2];
	int scratch[3];
	ktp_hnv_mask_t m;

	Q_memset(leafs, 0, sizeof(leafs));
	Q_memset(nodes, 0, sizeof(nodes));
	for (int i = 0; i < 4; i++)
		leafs[i].contents = CONTENTS_EMPTY;

	// leafs[0] non-solid: the walk would read bit -1
	nodes[0].children[0] = (mnode_t *)&leafs[0];
	nodes[0].children[1] = (mnode_t *)&leafs[1];
	KTP_HnvBuild(&m, &nodes[0], leafs, 3, scratch, ktp_hnv_test_alloc);
	CHECK("leaf -1 falls back", m.fallback);

	// a leaf past the PVS row
	nodes[0].children[0] = (mnode_t *)&leafs[1];
	nodes[0].children[1] = (mnode_t *)&leafs[3];
	KTP_HnvBuild(&m, &nodes[0], leafs, 2, scratch, ktp_hnv_test_alloc);
	CHECK("leaf past the row falls back", m.fallback);

	// control: the same shape inside the row builds
	KTP_HnvBuild(&m, &nodes[0], leafs, 3, scratch, ktp_hnv_test_alloc);
	CHECK("in-row tree builds", !m.fallback);
	LONGS_EQUAL("leaves", 2, m.numLeafs);
	if (m.bits) Mem_Free(m.bits);
	if (m.order) Mem_Free(m.order);
}

// Leaf 0 (leafs[1]) alone in the row, the first bit of the first byte.
TEST(LeafZeroIsFound, KtpHeadnodeVis, 1000)
{
	mleaf_t leafs[10];
	mnode_t nodes[3];
	int scratch[9];
	ktp_hnv_mask_t m;
	unsigned char row[2] = { 0, 0 };

	Q_memset(leafs, 0, sizeof(leafs));
	Q_memset(nodes, 0, sizeof(nodes));
	leafs[0].contents = CONTENTS_SOLID;
	for (int i = 1; i < 10; i++)
		leafs[i].contents = CONTENTS_EMPTY;

	nodes[0].children[0] = &nodes[1];
	nodes[0].children[1] = (mnode_t *)&leafs[9];
	nodes[1].children[0] = (mnode_t *)&leafs[0];
	nodes[1].children[1] = (mnode_t *)&leafs[1];

	KTP_HnvBuild(&m, &nodes[0], leafs, 9, scratch, ktp_hnv_test_alloc);
	CHECK("builds", !m.fallback);
	LONGS_EQUAL("two leaves", 2, m.numLeafs);

	int leaf = -7;
	LONGS_EQUAL("empty row", 0, KTP_HnvTest(&m, row, &leaf));
	LONGS_EQUAL("untouched when hidden", -7, leaf);

	row[0] = 1;
	LONGS_EQUAL("leaf 0 visible", 1, KTP_HnvTest(&m, row, &leaf));
	LONGS_EQUAL("leaf 0 reported", 0, leaf);

	row[0] = 0;
	row[1] = 1;
	LONGS_EQUAL("leaf 8 visible", 1, KTP_HnvTest(&m, row, &leaf));
	LONGS_EQUAL("leaf 8 reported", 8, leaf);

	if (m.bits) Mem_Free(m.bits);
	if (m.order) Mem_Free(m.order);
}
