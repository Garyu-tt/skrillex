/* Object-file symbol lengths only. Never link or run this translation unit. */
#include "replay_compressed_disk.c"
#include "replay_disk.h"

#define WIDTH(tag, bytes) unsigned char layout_##tag[(bytes)]
WIDTH(chunk, REPLAY_COMPRESSED_CHUNK);
WIDTH(base_header, BASE_HEADER);
WIDTH(index_entry, INDEX_ENTRY);
WIDTH(cow_header, COW_HEADER);
WIDTH(map_header, MAP_HEADER);
WIDTH(map_entry, sizeof(*((ReplayCompressedDisk *)0)->map));
WIDTH(disk, sizeof(ReplayCompressedDisk));
WIDTH(stat, sizeof(struct stat));
WIDTH(compressed, sizeof(((ReplayCompressedDisk *)0)->compressed));
WIDTH(cache, sizeof(((ReplayCompressedDisk *)0)->cache));
WIDTH(scratch, sizeof(((ReplayCompressedDisk *)0)->scratch));
WIDTH(decoder_max, DECODER_MAX);
WIDTH(info, sizeof(ReplayCompressedDiskInfo));
WIDTH(adapter, sizeof(ReplayDisk));
WIDTH(segment, sizeof(SkrVirtioSplitSegment));
WIDTH(segments, sizeof(SkrVirtioSplitSegment) * SKR_VIRTIO_SPLIT_MAX_SIZE);
WIDTH(visited, SKR_VIRTIO_SPLIT_MAX_SIZE / 8);
WIDTH(sector, SKR_VIRTIO_BLOCK_SECTOR_SIZE);
