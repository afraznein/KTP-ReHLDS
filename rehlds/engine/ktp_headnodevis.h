/*
*	KTP: a precomputed answer to CM_HeadnodeVisible.
*
*	An entity spanning more than MAX_ENT_LEAFS leaves is tested by walking the
*	world tree under its headnode. That walk answers one question: does any
*	non-solid leaf under the node have its PVS bit set, and which is the first
*	one the walk reaches. The leaves under a node are fixed for the map, so the
*	set is built once per node as a bitmask and tested with an AND.
*
*	The walk is templated on the node and leaf types so the tests and the
*	offline BSP harness run this exact code, not a copy.
*/

#pragma once

#include <stdint.h>
#include <string.h>

#define KTP_HNV_CONTENTS_SOLID (-2)

typedef struct ktp_hnv_mask_s
{
	int firstByte;			// PVS byte the mask starts at
	int numBytes;
	int numLeafs;
	int ascending;			// walk order is ascending leaf number, so the lowest hit is the walk's first
	int fallback;			// the walk could not be mirrored exactly; use CM_HeadnodeVisible
	unsigned char *bits;
	int *order;				// walk order, kept only when !ascending
} ktp_hnv_mask_t;

// Same visiting order as CM_HeadnodeVisible: children[0] fully, then children[1].
// Fails on a leaf it cannot express as a PVS bit (leafs[0] non-solid, or past
// the row) and on more leaves than the map has, which only a broken tree yields.
template <typename Node, typename Leaf>
static void KTP_HnvCollect(Node *node, Leaf *leafs, int numleafs, int *out, int *count, int *bad)
{
	Leaf *leaf = (Leaf *)node;
	while (leaf && leaf->contents != KTP_HNV_CONTENTS_SOLID)
	{
		if (leaf->contents < 0)
		{
			int leafnum = (int)(leaf - leafs) - 1;
			if (leafnum < 0 || leafnum >= numleafs || *count >= numleafs)
			{
				*bad = 1;
				return;
			}
			out[(*count)++] = leafnum;
			return;
		}

		KTP_HnvCollect<Node, Leaf>(((Node *)leaf)->children[0], leafs, numleafs, out, count, bad);
		if (*bad)
			return;

		leaf = (Leaf *)((Node *)leaf)->children[1];
	}
}

// Fills *m for the subtree under head. scratch holds numleafs ints. alloc must
// return zeroed memory. Returns the bytes allocated.
template <typename Node, typename Leaf, typename Alloc>
static int KTP_HnvBuild(ktp_hnv_mask_t *m, Node *head, Leaf *leafs, int numleafs, int *scratch, Alloc alloc)
{
	int count = 0, bad = 0;

	memset(m, 0, sizeof(*m));
	KTP_HnvCollect<Node, Leaf>(head, leafs, numleafs, scratch, &count, &bad);
	if (bad)
	{
		m->fallback = 1;
		return 0;
	}

	m->numLeafs = count;
	m->ascending = 1;
	if (count == 0)
		return 0;

	int lo = scratch[0], hi = scratch[0];
	for (int i = 1; i < count; i++)
	{
		if (scratch[i] <= scratch[i - 1])
			m->ascending = 0;
		if (scratch[i] < lo) lo = scratch[i];
		if (scratch[i] > hi) hi = scratch[i];
	}

	m->firstByte = lo >> 3;
	m->numBytes = (hi >> 3) - m->firstByte + 1;
	m->bits = (unsigned char *)alloc(m->numBytes);
	if (!m->bits)
	{
		m->fallback = 1;
		return 0;
	}

	for (int i = 0; i < count; i++)
	{
		int b = scratch[i] - (m->firstByte << 3);
		m->bits[b >> 3] |= (unsigned char)(1 << (b & 7));
	}

	int bytes = m->numBytes;
	if (!m->ascending)
	{
		m->order = (int *)alloc(count * (int)sizeof(int));
		if (!m->order)
		{
			m->fallback = 1;
			return bytes;
		}
		memcpy(m->order, scratch, count * sizeof(int));
		bytes += count * (int)sizeof(int);
	}

	return bytes;
}

// The CM_HeadnodeVisible answer for a built, non-fallback mask: 1 with the
// first leaf the walk would reach in *first_visible_leafnum, else 0.
static inline int KTP_HnvTest(const ktp_hnv_mask_t *m, const unsigned char *visbits, int *first_visible_leafnum)
{
	const unsigned char *bits = m->bits;
	const unsigned char *row = visbits + m->firstByte;
	int n = m->numBytes;
	int i = 0;

	for (; i + 8 <= n; i += 8)
	{
		uint64_t a, b;
		memcpy(&a, bits + i, 8);
		memcpy(&b, row + i, 8);
		if (a & b)
			break;
	}

	for (; i < n; i++)
	{
		unsigned int v = bits[i] & row[i];
		if (!v)
			continue;

		int leafnum;
		if (m->ascending)
		{
			int bit = 0;
			while (!(v & (1u << bit)))
				bit++;
			leafnum = ((m->firstByte + i) << 3) + bit;
		}
		else
		{
			leafnum = -1;
			for (int k = 0; k < m->numLeafs; k++)
			{
				int l = m->order[k];
				if (visbits[l >> 3] & (1 << (l & 7)))
				{
					leafnum = l;
					break;
				}
			}
		}

		if (first_visible_leafnum)
			*first_visible_leafnum = leafnum;
		return 1;
	}

	return 0;
}

#ifndef KTP_HNV_STANDALONE
// ktp_headnode_mask 1: SV_CheckVisibility answers its headnode case from a
// per-node mask. 0: the stock walk. Same answer either way.
extern cvar_t ktp_headnode_mask;

// Drop every mask. Called when a map is spawned; also self-invalidates when the
// world model changes underneath it.
void KTP_HeadnodeMaskReset();

// Drop-in for CM_HeadnodeVisible(&g_psv.worldmodel->nodes[headnode], ...).
qboolean KTP_HeadnodeVisible(int headnode, unsigned char *visbits, int *first_visible_leafnum);
#endif
