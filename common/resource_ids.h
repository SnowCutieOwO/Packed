#pragma once
// Resource identifiers shared by the resource scripts and C++ sources.
#define PACKED_IDR_SFX_TEMPLATE 1001
// The SFX tool resources are XPRESS-packed with tools/rcpack.cpp.
#define PACKED_IDR_SEVENZIP_EXE 1002
#define PACKED_IDR_SEVENZIP_DLL 1003
#define PACKED_IDR_LICENSE_TEXT 1004

#define PACKED_IDI_SFX_ICON 101
#define PACKED_IDI_BUILDER_ICON 102
#define PACKED_IDR_MANIFEST 1

// Resources used by the builder itself (distinct from the resources compiled
// into the SFX stub, which it embeds as a template).
// The template resource is itself XPRESS-packed. The builder reads the 7-Zip
// engine from the unpacked template instead of embedding a second copy.
#define PACKED_IDR_BUILDER_SFX_TEMPLATE 2001
#define PACKED_IDR_BUILDER_ICON_FILE 2011
#define PACKED_IDR_BUILDER_ICON_FOLDER 2012
#define PACKED_IDR_BUILDER_ICON_ARCHIVE 2013
#define PACKED_IDR_BUILDER_ICON_PACKED 2014
#define PACKED_IDR_BUILDER_ICON_SFX 2015
#define PACKED_IDR_BUILDER_ICON_MAIN 2016
