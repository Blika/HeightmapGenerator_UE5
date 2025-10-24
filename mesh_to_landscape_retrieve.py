import unreal
import struct
import zlib

def write_16bit_png(file_path, height_data, width, height):
    print(f"Saving 16-bit PNG: {width}x{height}...")
    with open(file_path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n')
        ihdr_data = struct.pack('>IIBBBBB', width, height, 16, 0, 0, 0, 0)
        write_png_chunk(f, b'IHDR', ihdr_data)
        raw_data = bytearray()
        for y in range(height):
            raw_data.append(0)
            for x in range(width):
                value = height_data[y * width + x]
                raw_data.extend(struct.pack('>H', value)) 
        
        compressed_data = zlib.compress(bytes(raw_data))
        write_png_chunk(f, b'IDAT', compressed_data)
        write_png_chunk(f, b'IEND', b'')
    print(f"PNG saved")

def write_png_chunk(file, chunk_type, chunk_data):
    file.write(struct.pack('>I', len(chunk_data)))
    file.write(chunk_type)
    file.write(chunk_data)
    crc = zlib.crc32(chunk_type)
    crc = zlib.crc32(chunk_data, crc)
    file.write(struct.pack('>I', crc & 0xffffffff))

if unreal.HeightmapGeneratorBPLibrary.is_heightmap_generation_complete():
    print("Retrieving data...")
    height_data = unreal.HeightmapGeneratorBPLibrary.get_generated_heightmap_data()
    if len(height_data) > 0:
        resolution_x = 2049
        resolution_y = 2049
        output_path = "D:/heightmap.png"
        write_16bit_png(output_path, height_data, resolution_x, resolution_y)
        print(f"heightmap saved to: {output_path}")
    else:
        print("No data received")
else:
    print("Heightmap is still generating")