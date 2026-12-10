import sys, os, shutil, subprocess

SECTOR_SIZE = 512
CLUSTER_SECTORS = 8
CLUSTER_SIZE = SECTOR_SIZE * CLUSTER_SECTORS
STAGE2_START_LBA = 1
KERNEL_START_LBA = 5
MAX_FILES = 4096
MAX_CLUSTER_LIMIT = 65534   # cluster numbers are uint16_t; 0x0000 and 0xFFFF reserved
FILE_STRUCT_SIZE = 76


def create_sparse_image(path, total_bytes):
    """Create a sparse raw image so only written blocks use host disk space."""
    qemu_img = shutil.which("qemu-img")
    if not qemu_img:
        return False
    if os.path.exists(path):
        os.remove(path)
    result = subprocess.run(
        [qemu_img, "create", "-f", "raw", path, str(total_bytes)],
        capture_output=True)
    return result.returncode == 0


def compute_layout(fs_table_lba, fs_table_sectors, total_sectors):
    """Size the CawFS volume to fill the image exactly.

    The FAT length depends on the cluster count and the cluster count depends
    on where the FAT ends, so settle both by iteration (it converges in two or
    three steps).
    """
    clusters = MAX_CLUSTER_LIMIT
    cawfat_sectors = 0
    data_start_lba = 0
    for _ in range(16):
        cawfat_sectors = (clusters * 2 + SECTOR_SIZE - 1) // SECTOR_SIZE
        data_start_lba = fs_table_lba + fs_table_sectors + cawfat_sectors
        available = (total_sectors - data_start_lba) // CLUSTER_SECTORS
        if available < 1:
            return None
        if available > MAX_CLUSTER_LIMIT:
            available = MAX_CLUSTER_LIMIT
        if available == clusters:
            break
        clusters = available
    return clusters, cawfat_sectors, data_start_lba


def build_image(boot_bin, stage2_bin, kernel_bin, recovery_bin, apps_dir, output_img, size_mb=32, max_files=MAX_FILES):
    with open(boot_bin, 'rb') as f:
        boot_data = f.read()
    if len(boot_data) != SECTOR_SIZE:
        print("Error: Bootloader must be exactly 512 bytes!")
        return False
    with open(stage2_bin, 'rb') as f:
        stage2_data = f.read()
    with open(kernel_bin, 'rb') as f:
        kernel_data = f.read()
    with open(recovery_bin, 'rb') as f:
        recovery_data = f.read()  
    kernel_sectors = (len(kernel_data) + SECTOR_SIZE - 1) // SECTOR_SIZE
    recovery_sectors = (len(recovery_data) + SECTOR_SIZE - 1) // SECTOR_SIZE
    fs_table_bytes = max_files * FILE_STRUCT_SIZE
    fs_table_sectors = (fs_table_bytes + SECTOR_SIZE - 1) // SECTOR_SIZE
    recovery_start_lba = KERNEL_START_LBA + kernel_sectors + 2
    fs_table_lba   = recovery_start_lba + recovery_sectors + 10

    total_sectors = size_mb * 1024 * 1024 // SECTOR_SIZE
    layout = compute_layout(fs_table_lba, fs_table_sectors, total_sectors)
    if layout is None:
        print(f"Error: {size_mb} MB is too small for the FS metadata "
              f"(needs more than {(fs_table_lba + fs_table_sectors + 1) * SECTOR_SIZE:,} bytes)")
        return False
    max_clusters, cawfat_sectors, data_start_lba = layout
    cawfat_lba = fs_table_lba + fs_table_sectors
    total_bytes = total_sectors * SECTOR_SIZE

    print(f"--- CawOS FS Разметка ---")
    print(f"MAX_FILES:      {max_files} (Занимает {fs_table_sectors} секторов)")
    print(f"MAX_CLUSTERS:   {max_clusters} (Занимает {cawfat_sectors} секторов)")
    print(f"Cluster size:   {CLUSTER_SIZE} bytes ({CLUSTER_SECTORS} sectors)")
    print(f"FS Table LBA:   {fs_table_lba}")
    print(f"CawFAT LBA:     {cawfat_lba}")
    print(f"Data Start LBA: {data_start_lba}")
    print(f"-------------------------")
    print(f"Image size:     {total_bytes:,} bytes ({total_sectors} sectors)")
    print(f"Volume size:    {max_clusters * CLUSTER_SIZE:,} bytes "
          f"({max_clusters * CLUSTER_SIZE // (1024 * 1024)} MB)")
    if create_sparse_image(output_img, total_bytes):
        with open(output_img, 'r+b') as f:
            f.seek(0)
            f.write(boot_data)
            f.seek(STAGE2_START_LBA * SECTOR_SIZE)
            f.write(stage2_data)
            f.seek(KERNEL_START_LBA * SECTOR_SIZE)
            f.write(kernel_data)
            f.seek(recovery_start_lba * SECTOR_SIZE)
            f.write(recovery_data)
        print("Image type:     sparse raw (only written blocks use disk space)")
    else:
        img = bytearray(total_bytes)
        img[0:len(boot_data)] = boot_data
        off = STAGE2_START_LBA * SECTOR_SIZE
        img[off:off+len(stage2_data)] = stage2_data
        off = KERNEL_START_LBA * SECTOR_SIZE
        img[off:off+len(kernel_data)] = kernel_data
        off = recovery_start_lba * SECTOR_SIZE
        img[off:off+len(recovery_data)] = recovery_data
        with open(output_img, 'wb') as f:
            f.write(img)
        print("Image type:     dense raw (qemu-img not found)")
    cmd = [
        "python", "scripts/pack_fs.py",
        output_img, apps_dir,
        str(fs_table_lba), str(data_start_lba),
        str(fs_table_sectors), str(max_files), str(max_clusters),
        str(CLUSTER_SECTORS)
    ]
    result = subprocess.run(cmd)
    if result.returncode != 0:
        print("Error packing filesystem!")
        return False
    actual_bytes = os.path.getsize(output_img)
    if actual_bytes != total_bytes:
        print(f"Error: packed files do not fit into {size_mb} MB "
              f"(image grew to {actual_bytes:,} bytes). Increase --size.")
        return False
    with open("include/fs_config.h", "w") as f:
        f.write(f"""#ifndef FS_CONFIG_H
#define FS_CONFIG_H

#define MAX_FILES {max_files}
#define MAX_CLUSTERS {max_clusters}
#define CLUSTER_SIZE {CLUSTER_SIZE}
#define CLUSTER_SECTORS {CLUSTER_SECTORS}
#define FS_TABLE_LBA {fs_table_lba}
#define FS_TABLE_SECTORS {fs_table_sectors}
#define CAWFAT_SECTORS {cawfat_sectors}
#define DATA_REGION_START {data_start_lba}

#endif
""")
    print(f"Generated fs_config.h")
    return True
if __name__ == "__main__":
    if len(sys.argv) < 7:
        print("Usage: build_img.py boot.bin stage2.bin kernel.bin recovery.bin apps_dir output.img [size_mb] [max_files]")
        sys.exit(1)
    size = int(sys.argv[7]) if len(sys.argv) > 7 else 32
    max_files = int(sys.argv[8]) if len(sys.argv) > 8 else MAX_FILES
    success = build_image(sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4],
                          sys.argv[5], sys.argv[6], size, max_files)
    sys.exit(0 if success else 1)
