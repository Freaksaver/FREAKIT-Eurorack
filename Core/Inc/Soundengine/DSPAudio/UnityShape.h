/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* Flash-only cache for the small-signal half of the odd input shaper. */
enum { SVF_UNITY_MAX = 4096 };
typedef struct { float value[SVF_UNITY_MAX + 1]; } UnityShape;

#ifdef __cplusplus
extern "C" {
#endif
extern const UnityShape SVF_unityTable;
extern unsigned SVF_unityReady;
void SVF_prepareUnity(void);
#ifdef __cplusplus
}
#endif
