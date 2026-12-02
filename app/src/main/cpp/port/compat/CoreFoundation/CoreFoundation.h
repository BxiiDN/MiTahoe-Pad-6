/* MiTahoe Android port: the engine keeps a retained "display layer". On Android
   that object is an ANativeWindow, retained through hooks the JNI glue installs
   (ANativeWindow_acquire / ANativeWindow_release). SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_COREFOUNDATION_H
#define MITAHOE_COREFOUNDATION_H
typedef const void *CFTypeRef;
extern void (*mitahoe_layer_retain)(const void *);
extern void (*mitahoe_layer_release)(const void *);
static inline CFTypeRef CFRetain(CFTypeRef o) { if (o && mitahoe_layer_retain) mitahoe_layer_retain(o); return o; }
static inline void CFRelease(CFTypeRef o) { if (o && mitahoe_layer_release) mitahoe_layer_release(o); }
#endif
