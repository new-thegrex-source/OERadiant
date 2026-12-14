#ifndef OE_DS_SPRITE_FIT_H
#define OE_DS_SPRITE_FIT_H

#include <string.h>

/* Bounds in the original sprite canvas, with V increasing downwards. */
typedef struct {
	float left, top, right, bottom;
} oeDsSpriteRect_t;

typedef enum {
	OE_DS_PROP, OE_DS_FACE_CAMERA, OE_DS_FACE_OUT
} oeDsSpriteFacing_t;

static inline oeDsSpriteFacing_t OE_DsSpriteFacing(const char *model) {
	const char *name = strrchr(model, '/');
	if (strstr(model, "/npc/") || strstr(model, "/monsters/"))
		return OE_DS_FACE_CAMERA;
	/* The message scroll and switch plates are modelled facing local +X. */
	if (name && (!strcmp(name, "/ds_0b4_fit.md3") ||
	             !strcmp(name, "/ds_0ad_fit.md3") || !strcmp(name, "/ds_0ae_fit.md3")))
		return OE_DS_FACE_OUT;
	return OE_DS_PROP;
}

static inline float OE_DsSpriteFitScale(const float mins[3], const float maxs[3],
		float width, float height, oeDsSpriteFacing_t facing) {
	const float x = maxs[0] - mins[0], y = maxs[1] - mins[1], z = maxs[2] - mins[2];
	const float modelWidth = facing == OE_DS_PROP && x > y ? x : y;
	float byWidth, byHeight;
	if (!(modelWidth > 0.01f && z > 0.01f && width > 0.01f && height > 0.01f))
		return 0.0f;
	byWidth = width / modelWidth;
	byHeight = height / z;
	return byWidth < byHeight ? byWidth : byHeight;
}

#endif
