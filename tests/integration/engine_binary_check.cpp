#include "game/game_connection.h"
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>
#include <windows.h>

using namespace lobbyscreening;

int wmain(int argc, wchar_t** argv) {
    assert(argc == 4);
    // Map file bytes ourselves: never LoadLibrary or execute a game binary in a test host.
    assert(!sample_game_connection().available);
    assert(!supported_engine_file(argv[2]) && !supported_matchmaking_file(argv[1]) && !supported_game_ui_file(argv[1]));
    const std::uint32_t image_sizes[] = {0, 0x73f000u, 0x8a000u, 0x263000u};
    const std::uint32_t timestamps[] = {0, 0x6afcb59cu, 0x6af3cbfdu, 0x6a440e8au};
    const std::uint32_t mutation_rvas[] = {0, 0x5f1a0, 0x1bd30, 0x4aba0};
    for (int artifact = 1; artifact < argc; ++artifact) {
        assert(artifact == 1 ? supported_engine_file(argv[artifact]) : artifact == 2 ? supported_matchmaking_file(argv[artifact]) : supported_game_ui_file(argv[artifact]));
        std::ifstream file(std::filesystem::path(argv[artifact]), std::ios::binary);
        std::vector<unsigned char> raw((std::istreambuf_iterator<char>(file)), {});
        assert(raw.size() > sizeof(IMAGE_DOS_HEADER));
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(raw.data());
        assert(dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(raw.data() + dos->e_lfanew);
        assert(nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386);
        assert(nt->OptionalHeader.SizeOfImage == image_sizes[artifact]);
        assert(nt->FileHeader.TimeDateStamp == timestamps[artifact]);
        std::vector<unsigned char> mapped(nt->OptionalHeader.SizeOfImage);
        std::memcpy(mapped.data(), raw.data(), nt->OptionalHeader.SizeOfHeaders);
        const auto* sections = IMAGE_FIRST_SECTION(nt);
        for (int index = 0; index < nt->FileHeader.NumberOfSections; ++index) {
            const auto& section = sections[index];
            assert(static_cast<std::size_t>(section.PointerToRawData) + section.SizeOfRawData <= raw.size());
            assert(static_cast<std::size_t>(section.VirtualAddress) + section.SizeOfRawData <= mapped.size());
            std::memcpy(mapped.data() + section.VirtualAddress, raw.data() + section.PointerToRawData, section.SizeOfRawData);
        }
        std::uintptr_t image_base = nt->OptionalHeader.ImageBase;
        const GameMemoryReader read = [&](std::uintptr_t address, void* destination, std::size_t size) {
            if (address < image_base || address - image_base > mapped.size() || size > mapped.size() - (address - image_base)) return false;
            std::memcpy(destination, mapped.data() + address - image_base, size);
            return true;
        };
        const auto validate = [&]() { return artifact == 1 ? validate_engine_layout(read, image_base) : artifact == 2 ? validate_matchmaking_layout(read, image_base) : validate_lobby_ui_layout(read, image_base); };
        assert(validate());
        const std::uint32_t delta = 0x40000000;
        const auto relocation = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
        for (std::size_t cursor = relocation.VirtualAddress; cursor < relocation.VirtualAddress + relocation.Size;) {
            const auto* block = reinterpret_cast<const IMAGE_BASE_RELOCATION*>(mapped.data() + cursor);
            assert(block->SizeOfBlock >= sizeof(*block) && cursor + block->SizeOfBlock <= mapped.size());
            const auto* entries = reinterpret_cast<const WORD*>(block + 1);
            const auto count = (block->SizeOfBlock - sizeof(*block)) / sizeof(WORD);
            for (std::size_t index = 0; index < count; ++index) {
                if ((entries[index] >> 12) != IMAGE_REL_BASED_HIGHLOW) continue;
                const auto offset = block->VirtualAddress + (entries[index] & 0xfff);
                assert(offset + 4 <= mapped.size());
                auto* pointer = reinterpret_cast<std::uint32_t*>(mapped.data() + offset);
                *pointer += delta;
            }
            cursor += block->SizeOfBlock;
        }
        image_base += delta;
        assert(validate());
        mapped[mutation_rvas[artifact]] ^= 1;
        assert(!validate());
    }
    std::cout << "Current x86 engine, matchmaking and GameUI fingerprints, entry points and ASLR checks passed\n";
}
