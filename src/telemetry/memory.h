// telemetry/memory: what holds the memory. A list of parts, each with its bytes: parts of Rev
// (its documents, syntax trees, images...), most of them estimated from what they hold, and the
// programs it started, measured by the system. memory_parts orders them, the largest first,
// and adds what the parts of Rev leave out of its whole footprint as "Other".
//
//   MemoryPart parts[8];
//   u32 n = 0;
//   parts[n++] = (MemoryPart){.group = MEMORY_REV, .name = "Documents", .bytes = b};
//   u32 shown = memory_parts(parts, n, footprint, out, ARRAY_LEN(out));
#ifndef REV_TELEMETRY_MEMORY_H
#define REV_TELEMETRY_MEMORY_H

#include "base/base.h"

#define MEMORY_PARTS_MAX 48
#define MEMORY_NAME_MAX 48

typedef enum MemoryGroup { MEMORY_REV, MEMORY_PROCESS } MemoryGroup;

typedef struct MemoryPart {
    u8 group; // MemoryGroup
    char name[MEMORY_NAME_MAX];
    u64 bytes;
    bool estimated; // counted from what it holds, not measured
} MemoryPart;

// The parts with bytes, and "Other" (estimated) for what Rev's footprint holds beyond its parts,
// the largest first (Rev's before a program's of the same size, then by name). When the parts
// of Rev add up to more than the footprint, there is no "Other". Returns how many, at most cap.
u32 memory_parts(const MemoryPart *parts, u32 count, u64 footprint, MemoryPart *out, u32 cap);

#endif
