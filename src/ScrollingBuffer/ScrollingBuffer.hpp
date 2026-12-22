#ifndef __SCROLLINGBUFFER_HPP
#define __SCROLLINGBUFFER_HPP

#include <cstring>
#include <mutex>
#include <vector>

template <typename T>
class ScrollingBuffer
{
   public:
	ScrollingBuffer()
	{
		data.resize(maxSize);
		dataCopy.resize(maxSize);
	}
	~ScrollingBuffer() = default;

	void addPoint(T x)
	{
		std::lock_guard<std::mutex> lock(mtx);
		if (maxSize == 0)
			return;
		data[offset] = x;
		offset = (offset + 1) % maxSize;
		if (offset == 0)
			isFull = true;
		++totalWritten;
	}

	uint32_t getSize() const
	{
		std::lock_guard<std::mutex> lock(mtx);
		return isFull ? maxSize : offset;
	}

	T* getFirstElement() const
	{
		std::lock_guard<std::mutex> lock(mtx);
		return data.data();
	}
	void copyData()
	{
		std::lock_guard<std::mutex> lock(mtx);
		const uint32_t size = isFull ? maxSize : offset;
		if (size == 0 || totalWritten == copiedUpTo)
			return;
		const uint64_t delta = totalWritten - copiedUpTo;
		if (delta >= size)
		{
			std::memcpy(dataCopy.data(), data.data(), size * sizeof(data[0]));
		}
		else
		{
			const uint32_t count = static_cast<uint32_t>(delta);
			const uint32_t start = (offset + maxSize - count) % maxSize;
			if (start + count <= maxSize)
			{
				std::memcpy(dataCopy.data() + start, data.data() + start, count * sizeof(data[0]));
			}
			else
			{
				const uint32_t first = maxSize - start;
				std::memcpy(dataCopy.data() + start, data.data() + start, first * sizeof(data[0]));
				std::memcpy(dataCopy.data(), data.data(), (count - first) * sizeof(data[0]));
			}
		}
		copiedUpTo = totalWritten;
	}

	T* getFirstElementCopy() const
	{
		std::lock_guard<std::mutex> lock(mtx);
		return dataCopy.data();
	}

	T* getLastElement()
	{
		std::lock_guard<std::mutex> lock(mtx);
		if (data.empty())
			return nullptr;
		return &data[offset > 0 ? offset - 1 : 0];
	}

	T getNewestValue()
	{
		std::lock_guard<std::mutex> lock(mtx);
		if (data.empty())
			return T{};
		return data[offset > 0 ? offset - 1 : 0];
	}

	T getOldestValue()
	{
		std::lock_guard<std::mutex> lock(mtx);
		if (data.empty())
			return T{};
		if (isFull)
			return data[offset < maxSize ? offset : 0];
		return data[0];
	}

	uint32_t getOffset() const
	{
		std::lock_guard<std::mutex> lock(mtx);
		return offset;
	}

	uint32_t getOldestIndex() const
	{
		std::lock_guard<std::mutex> lock(mtx);
		return isFull ? offset : 0;
	}

	uint32_t getSizeUnlockedCheck() const { return isFull ? maxSize : offset; }

	void erase()
	{
		std::lock_guard<std::mutex> lock(mtx);
		offset = 0;
		isFull = false;
		totalWritten = 0;
		copiedUpTo = 0;
	}

	/* Atomically replace buffer contents with a newly uploaded high-speed frame. */
	void replaceAll(const std::vector<T>& src)
	{
		std::lock_guard<std::mutex> lock(mtx);
		if (src.empty())
		{
			offset = 0;
			isFull = false;
			totalWritten = 0;
			copiedUpTo = 0;
			return;
		}
		const uint32_t count = static_cast<uint32_t>(src.size());
		if (count >= maxSize)
		{
			maxSize = count + 1;
			data.resize(maxSize);
			dataCopy.resize(maxSize);
		}
		std::memcpy(data.data(), src.data(), count * sizeof(T));
		offset = count;
		isFull = false;
		/* Force full copy on the next copyData() call. */
		copiedUpTo = 0;
		totalWritten = maxSize;
	}

	void setMaxSize(uint32_t newMaxSize)
	{
		std::lock_guard<std::mutex> lock(mtx);
		if (newMaxSize == 0)
			newMaxSize = 1;
		if (newMaxSize == maxSize)
			return;
		maxSize = newMaxSize;
		data.assign(maxSize, T{});
		dataCopy.assign(maxSize, T{});
		offset = 0;
		isFull = false;
		totalWritten = 0;
		copiedUpTo = 0;
	}

	uint32_t getMaxSize() const
	{
		std::lock_guard<std::mutex> lock(mtx);
		return maxSize;
	}

	uint32_t getIndexFromvalue(double value)
	{
		std::lock_guard<std::mutex> lock(mtx);
		const uint32_t size = isFull ? maxSize : offset;
		if (size == 0)
			return 0;
		for (uint32_t t = 0; t < size; t++)
		{
			double first = data[t];

			if ((t + 1) >= size)
				return size - 1;

			double second = data[t + 1];
			if (value >= first && value < second)
				return t;
		}
		return 0;
	}

	std::vector<double> getLinearData(size_t startIndex, size_t stopIndex)
	{
		std::lock_guard<std::mutex> lock(mtx);
		std::vector<double> vec;

		const uint32_t size = isFull ? maxSize : offset;
		if (size == 0)
			return vec;

		if (startIndex >= size)
			startIndex = size - 1;
		if (stopIndex > size)
			stopIndex = size;
		if (startIndex < stopIndex)
			vec.insert(vec.end(), data.begin() + startIndex, data.begin() + stopIndex);
		else if (startIndex > stopIndex || (isFull && startIndex == stopIndex))
		{
			vec.insert(vec.end(), data.begin() + startIndex, data.begin() + size);
			vec.insert(vec.end(), data.begin(), data.begin() + stopIndex);
		}
		else if (startIndex == stopIndex)
			vec.insert(vec.end(), data.begin(), data.begin() + size);

		return vec;
	}

	/* Byte size of the ring storage actually allocated for this buffer. */
	size_t getCapacityBytes() const
	{
		std::lock_guard<std::mutex> lock(mtx);
		return data.capacity() * sizeof(T);
	}

   private:
	mutable std::mutex mtx;
	uint32_t maxSize = 10000;
	uint32_t offset = 0;
	bool isFull = false;
	uint64_t totalWritten = 0;
	uint64_t copiedUpTo = 0;
	mutable std::vector<T> data;
	mutable std::vector<T> dataCopy;
};

#endif
