#include "wiGraphicsMemoryStats.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace wi::graphics::memstats
{
	namespace
	{
		struct Record
		{
			Category category = Category::Texture;
			uint64_t bytes = 0;
			uint32_t width = 0;
			uint32_t height = 0;
			uint32_t mips = 0;
			Format format = Format::UNKNOWN;
			std::string name;
		};

		std::mutex locker;
		std::unordered_map<const void*, Record> records;
		uint64_t totals[size_t(Category::Count)] = {};
		uint32_t counts[size_t(Category::Count)] = {};
		std::atomic<uint64_t> budget_cap{ 0 };
		std::atomic<uint64_t> driver_budget_seen{ 0 };
	}

	const char* CategoryName(Category category)
	{
		switch (category)
		{
		case Category::Texture: return "textures";
		case Category::RenderTarget: return "render_targets";
		case Category::DepthStencil: return "depth_stencil";
		case Category::StorageTexture: return "storage_textures";
		case Category::Geometry: return "geometry";
		case Category::Buffer: return "buffers";
		case Category::AliasPool: return "alias_tile_pools";
		case Category::Staging: return "staging";
		case Category::AccelStructure: return "accel_structures";
		default: return "unknown";
		}
	}

	Category Classify(const TextureDesc& desc)
	{
		if (desc.usage == Usage::UPLOAD || desc.usage == Usage::READBACK)
			return Category::Staging;
		if ((desc.misc_flags & ResourceMiscFlag::ALIASING) != ResourceMiscFlag::NONE) // any of the three aliasing / tile pool kinds
			return Category::AliasPool;
		if (has_flag(desc.bind_flags, BindFlag::DEPTH_STENCIL))
			return Category::DepthStencil;
		if (has_flag(desc.bind_flags, BindFlag::RENDER_TARGET))
			return Category::RenderTarget;
		if (has_flag(desc.bind_flags, BindFlag::UNORDERED_ACCESS))
			return Category::StorageTexture;
		return Category::Texture;
	}

	Category Classify(const GPUBufferDesc& desc)
	{
		if (desc.usage == Usage::UPLOAD || desc.usage == Usage::READBACK)
			return Category::Staging;
		if ((desc.misc_flags & ResourceMiscFlag::ALIASING) != ResourceMiscFlag::NONE) // any of the three aliasing / tile pool kinds
			return Category::AliasPool;
		if (has_flag(desc.bind_flags, BindFlag::VERTEX_BUFFER) || has_flag(desc.bind_flags, BindFlag::INDEX_BUFFER))
			return Category::Geometry;
		return Category::Buffer;
	}

	void Track(const void* key, Category category, uint64_t bytes, const TextureDesc* texture_desc)
	{
		if (key == nullptr || bytes == 0)
			return;
		std::scoped_lock lck(locker);
		Record& record = records[key];
		if (record.bytes > 0)
		{
			// re-tracked (should not happen, but keep the totals honest)
			totals[size_t(record.category)] -= record.bytes;
			counts[size_t(record.category)]--;
		}
		record.category = category;
		record.bytes = bytes;
		if (texture_desc != nullptr)
		{
			record.width = texture_desc->width;
			record.height = texture_desc->height;
			record.mips = texture_desc->mip_levels;
			record.format = texture_desc->format;
		}
		totals[size_t(category)] += bytes;
		counts[size_t(category)]++;
	}

	void Untrack(const void* key)
	{
		if (key == nullptr)
			return;
		std::scoped_lock lck(locker);
		auto it = records.find(key);
		if (it == records.end())
			return;
		totals[size_t(it->second.category)] -= it->second.bytes;
		counts[size_t(it->second.category)]--;
		records.erase(it);
	}

	void SetName(const void* key, const char* name)
	{
		if (key == nullptr || name == nullptr)
			return;
		std::scoped_lock lck(locker);
		auto it = records.find(key);
		if (it != records.end())
		{
			it->second.name = name;
		}
	}

	Snapshot GetSnapshot(size_t top_count, Category only)
	{
		Snapshot snapshot;
		std::scoped_lock lck(locker);
		for (size_t i = 0; i < size_t(Category::Count); ++i)
		{
			snapshot.bytes[i] = totals[i];
			snapshot.counts[i] = counts[i];
			if (Category(i) != Category::Staging)
			{
				snapshot.total_tracked += totals[i];
			}
		}
		if (top_count > 0)
		{
			wi::vector<const Record*> sorted;
			sorted.reserve(records.size());
			for (auto& x : records)
			{
				if (only == Category::Count || x.second.category == only)
				{
					sorted.push_back(&x.second);
				}
			}
			const size_t count = std::min(top_count, sorted.size());
			std::partial_sort(sorted.begin(), sorted.begin() + count, sorted.end(), [](const Record* a, const Record* b) {
				return a->bytes > b->bytes;
			});
			snapshot.largest.reserve(count);
			for (size_t i = 0; i < count; ++i)
			{
				const Record& r = *sorted[i];
				Entry& entry = snapshot.largest.emplace_back();
				entry.name = r.name.empty() ? "(unnamed)" : r.name;
				entry.category = r.category;
				entry.bytes = r.bytes;
				entry.width = r.width;
				entry.height = r.height;
				entry.mips = r.mips;
				entry.format = r.format;
			}
		}
		return snapshot;
	}

	void SetBudgetCap(uint64_t bytes)
	{
		budget_cap.store(bytes);
	}

	uint64_t GetBudgetCap()
	{
		return budget_cap.load();
	}

	uint64_t ApplyBudgetCap(uint64_t driver_budget)
	{
		driver_budget_seen.store(driver_budget);
		const uint64_t cap = budget_cap.load();
		return (cap > 0 && (driver_budget == 0 || cap < driver_budget)) ? cap : driver_budget;
	}

	uint64_t GetDriverBudget()
	{
		return driver_budget_seen.load();
	}
}
