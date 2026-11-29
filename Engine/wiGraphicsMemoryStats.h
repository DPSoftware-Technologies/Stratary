#pragma once
// SIMTARY: per-category video memory accounting.
//
// The device backends (DX12, Vulkan) report every resource that owns its own allocation here,
// and drop it again when the resource dies. That gives a breakdown the driver budget alone
// cannot: how much of the used VRAM is asset textures, render targets, geometry, BVH...
// It also holds an optional budget cap, so a big desktop GPU can behave like a 1.5 GB one
// (texture streaming and the report both see the capped budget).
#include "CommonInclude.h"
#include "wiGraphics.h"

#include <string>

namespace wi::graphics::memstats
{
	enum class Category : uint8_t
	{
		Texture,		// sampled-only textures: assets, LUTs, fonts
		RenderTarget,	// colour render targets
		DepthStencil,	// depth / shadow maps
		StorageTexture,	// UAV textures that are not render targets (GI volumes, history, compute outputs)
		Geometry,		// vertex / index buffers
		Buffer,			// structured / raw / constant / indirect buffers
		AliasPool,		// aliasing heaps and sparse tile pools (terrain virtual texture pages live here)
		Staging,		// UPLOAD / READBACK memory (system memory on discrete GPUs)
		AccelStructure,	// ray tracing BLAS / TLAS
		Count
	};
	const char* CategoryName(Category category);

	Category Classify(const TextureDesc& desc);
	Category Classify(const GPUBufferDesc& desc);

	// key = the backend's internal resource object, unique while the resource lives
	void Track(const void* key, Category category, uint64_t bytes, const TextureDesc* texture_desc = nullptr);
	void Untrack(const void* key);
	void SetName(const void* key, const char* name);

	struct Entry
	{
		std::string name;
		Category category = Category::Texture;
		uint64_t bytes = 0;
		uint32_t width = 0;
		uint32_t height = 0;
		uint32_t mips = 0;
		Format format = Format::UNKNOWN;
	};
	struct Snapshot
	{
		uint64_t bytes[size_t(Category::Count)] = {};
		uint32_t counts[size_t(Category::Count)] = {};
		uint64_t total_tracked = 0;	// without Staging (that is not video memory on a discrete GPU)
		wi::vector<Entry> largest;	// biggest resources first
	};
	// top_count: how many of the largest resources to list (0 = none)
	Snapshot GetSnapshot(size_t top_count, Category only = Category::Count);

	// Budget cap in bytes, 0 = no cap (use what the driver reports)
	void SetBudgetCap(uint64_t bytes);
	uint64_t GetBudgetCap();
	// Applies the cap to a driver-reported budget (the backends' GetMemoryUsage call it) and
	//	remembers the uncapped value for GetDriverBudget()
	uint64_t ApplyBudgetCap(uint64_t driver_budget);
	uint64_t GetDriverBudget();
}
