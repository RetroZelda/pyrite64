#include "debug/tweakableVars.h"
#include "debug/debugMenu.h" 

#include "lib/hash.h"
#include "eeprom.h"

#include <cstring>
#include <unordered_map>
#include <string>
#include <vector>

namespace P64::Debug::TweakableVars
{
    // Identifies saved variables. Versioned: since the meter-based engine (0.11) lengths are meters,
    // so variables saved by earlier versions are ignored instead of loading in the wrong units.
    constexpr uint32_t DATA_HEADER = Lib::Hash::fnv32("MENU VARS 2");

    // These two pools live for the entire lifetime of the program
    static std::vector<Menu> submenuPool;
    static std::vector<std::string> menuStringPool;

    // Returns a pointer to a string that will never be destroyed
    static const char* internString(const std::string& str)
    {
        menuStringPool.push_back(str);
        return menuStringPool.back().c_str();
    }

    // Recursive helper that creates the whole chain of submenus on demand
    static Menu* ensureMenu(const std::string& prefix,
                            std::unordered_map<std::string, Menu*>& pathToMenu)
    {
        std::unordered_map<std::string, Menu*>::iterator it = pathToMenu.find(prefix);
        if (it != pathToMenu.end())
        {
            return it->second;
        }

        submenuPool.emplace_back();
        Menu* newMenu = &submenuPool.back();

        if (!prefix.empty())
        {
            size_t lastPipe = prefix.find_last_of('|');
            std::string parentPrefix = (lastPipe == std::string::npos) ? "" : prefix.substr(0, lastPipe);
            std::string name         = (lastPipe == std::string::npos) ? prefix : prefix.substr(lastPipe + 1);

            Menu* parent = ensureMenu(parentPrefix, pathToMenu);

            // Use interned string so the submenu name never becomes invalid
            const char* safeName = internString(name);
            parent->add(safeName, *newMenu);
        }

        pathToMenu[prefix] = newMenu;
        return newMenu;
    }
    
    // =====================================================================
    // buildMenu() - uses new Menu fluent API + MenuItemType directly
    // =====================================================================
    void buildMenu(const char* rootMenuName)
    {
        Menu& root = Debug::Overlay::addCustomMenu(rootMenuName);
        const std::vector<RegisteredDebugVar>& allVars = DebugRegistry::Get().GetAllVars();

        // Clear both pools so we start fresh every time the menu is rebuilt
        submenuPool.clear();
        menuStringPool.clear();

        // Rough estimate: we will need at least one string per variable + submenus
        submenuPool.reserve(allVars.size());
        menuStringPool.reserve(allVars.size() * 2);

        // Quick lookup: full prefix path → Menu*
        std::unordered_map<std::string, Menu*> pathToMenu;
        pathToMenu[""] = &root;

        for (size_t i = 0; i < allVars.size(); ++i)
        {
            const RegisteredDebugVar& var = allVars[i];

            std::string fullPath = var.path;
            size_t lastPipe = fullPath.find_last_of('|');
            std::string submenuPrefix = (lastPipe == std::string::npos) ? "" : fullPath.substr(0, lastPipe);
            std::string displayName   = (lastPipe == std::string::npos) ? fullPath : fullPath.substr(lastPipe + 1);

            Menu* target = ensureMenu(submenuPrefix, pathToMenu);

            // Use interned string so the display name never becomes invalid
            const char* safeDisplayName = internString(displayName);

            switch (var.type)
            {
            case MenuItemType::BOOL:
                target->add(safeDisplayName, *static_cast<bool*>(var.ptr));
                break;

            case MenuItemType::U8:
                target->add(safeDisplayName, *static_cast<uint8_t*>(var.ptr),
                            0, 255, static_cast<uint8_t>(var.step));
                break;

            case MenuItemType::U16:
                target->add(safeDisplayName, *static_cast<uint16_t*>(var.ptr),
                            0, 65535, static_cast<uint16_t>(var.step));
                break;

            case MenuItemType::U32:
                target->add(safeDisplayName, *static_cast<uint32_t*>(var.ptr),
                            0, 0xFFFF, static_cast<uint32_t>(var.step));
                break;

            case MenuItemType::F32:
                target->add(safeDisplayName, *static_cast<float*>(var.ptr),
                            -1000000.0f, 1000000.0f, var.step);
                break;

            default:
                // unsupported type (signed ints, 64-bit, double etc.) - skip
                break;
            }
        }
    }

    // =====================================================================
    // Registry
    // =====================================================================
    const std::vector<RegisteredDebugVar>& DebugRegistry::GetAllVars() const { return m_vars; }
    std::vector<RegisteredDebugVar>& DebugRegistry::GetAllVars() { return m_vars; }

    void DebugRegistry::Register(const char* path, void* ptr, MenuItemType type, float step)
    {
        m_vars.push_back({P64::Lib::Hash::fnv32(path), path, ptr, type, step});
    }

    // =====================================================================
    // Saving: one block of bytes, kept by the game's storage or in the EEPROM
    //
    // The block: header (4 bytes), its total size in bytes (4), then for each variable the hash
    // of its path (4) and its value (1, 2 or 4 bytes), unaligned. This is compiled whether or not
    // DEBUG_MENU_ENABLED is defined: the engine is built apart from the game, without the game's
    // defines, and only the game's registrations decide whether there is anything to save.
    // =====================================================================
    static size_t automaticSaveOffset = static_cast<size_t>(-1);
    static Storage storage{};

    // A block larger than this is not one serialize() made (the largest EEPROM is 2 KB)
    constexpr uint32_t MAX_BLOCK_SIZE = 16 * 1024;

    static uint32_t valueSize(MenuItemType type)
    {
        switch (type)
        {
        case MenuItemType::BOOL: return sizeof(bool);
        case MenuItemType::U8:   return sizeof(uint8_t);
        case MenuItemType::U16:  return sizeof(uint16_t);
        case MenuItemType::U32:  return sizeof(uint32_t);
        case MenuItemType::F32:  return sizeof(float);
        default: return 0;
        }
    }

    void setStorage(const Storage& newStorage)
    {
        storage = newStorage;
    }

    int32_t getVariableSaveByteSize()
    {
        uint32_t total = sizeof(uint32_t) * 2; // header + size
        for (const RegisteredDebugVar& var : DebugRegistry::Get().GetAllVars())
        {
            uint32_t size = valueSize(var.type);
            if (size)total += sizeof(uint32_t) + size;
        }
        return static_cast<int32_t>(total);
    }

    uint32_t serialize(void* out, uint32_t maxSize)
    {
        uint32_t total = static_cast<uint32_t>(getVariableSaveByteSize());
        if (!out || maxSize < total)return 0;

        auto* bytes = static_cast<uint8_t*>(out);
        memcpy(bytes, &DATA_HEADER, sizeof(uint32_t));
        memcpy(bytes + sizeof(uint32_t), &total, sizeof(uint32_t));
        uint32_t pos = sizeof(uint32_t) * 2;

        for (const RegisteredDebugVar& var : DebugRegistry::Get().GetAllVars())
        {
            uint32_t size = valueSize(var.type);
            if (!size)continue;
            memcpy(bytes + pos, &var.pathHash, sizeof(uint32_t));
            memcpy(bytes + pos + sizeof(uint32_t), var.ptr, size);
            pos += sizeof(uint32_t) + size;
        }
        return pos;
    }

    int32_t deserialize(const void* data, uint32_t size)
    {
        const auto* bytes = static_cast<const uint8_t*>(data);
        if (!bytes || size < sizeof(uint32_t) * 2)return -1;

        uint32_t header = 0;
        uint32_t dataSize = 0;
        memcpy(&header, bytes, sizeof(uint32_t));
        memcpy(&dataSize, bytes + sizeof(uint32_t), sizeof(uint32_t));
        if (header != DATA_HEADER || dataSize < sizeof(uint32_t) * 2 || dataSize > MAX_BLOCK_SIZE)return -1;
        // A block cut short (saved with more variables than 'size' holds) is read as far as it goes
        uint32_t end = dataSize < size ? dataSize : size;

        std::vector<RegisteredDebugVar>& allVars = DebugRegistry::Get().GetAllVars();
        std::unordered_map<uint32_t, RegisteredDebugVar*> varMap;
        varMap.reserve(allVars.size());
        for (RegisteredDebugVar& var : allVars)varMap[var.pathHash] = &var;

        uint32_t pos = sizeof(uint32_t) * 2;
        while (pos + sizeof(uint32_t) <= end)
        {
            uint32_t hash = 0;
            memcpy(&hash, bytes + pos, sizeof(uint32_t));
            pos += sizeof(uint32_t);

            auto it = varMap.find(hash);
            // An unknown variable's size cannot be known, so reading stops (the ones read so far are right)
            if (it == varMap.end())break;

            uint32_t valSize = valueSize(it->second->type);
            if (!valSize || pos + valSize > end)break;
            memcpy(it->second->ptr, bytes + pos, valSize);
            pos += valSize;
        }
        return static_cast<int32_t>(dataSize);
    }

    int32_t enableAutomaticSaveVariables(bool enable, size_t desiredOffset)
    {
        automaticSaveOffset = (enable && eeprom_present() != EEPROM_NONE) ? desiredOffset : static_cast<size_t>(-1);
        return getVariableSaveByteSize();
    }

    int32_t getAutomaticSaveOffset()
    {
        return static_cast<int32_t>(automaticSaveOffset);
    }

    int32_t saveVariables(size_t offset)
    {
        if (eeprom_present() == EEPROM_NONE)return 0;
        std::vector<uint8_t> block(static_cast<size_t>(getVariableSaveByteSize()));
        uint32_t size = serialize(block.data(), block.size());
        if (!size || offset + size > eeprom_total_blocks() * EEPROM_BLOCK_SIZE)return 0;
        eeprom_write_bytes(block.data(), offset, size);
        return static_cast<int32_t>(size);
    }

    int32_t loadVariables(size_t offset)
    {
        if (eeprom_present() == EEPROM_NONE)return -1;
        size_t capacity = eeprom_total_blocks() * EEPROM_BLOCK_SIZE;
        if (offset + sizeof(uint32_t) * 2 > capacity)return -1;

        uint32_t head[2]{};
        eeprom_read_bytes(head, offset, sizeof(head));
        uint32_t dataSize = head[1];
        if (head[0] != DATA_HEADER || dataSize < sizeof(head) || dataSize > MAX_BLOCK_SIZE || offset + dataSize > capacity)return -1;

        std::vector<uint8_t> block(dataSize);
        eeprom_read_bytes(block.data(), offset, dataSize);
        return deserialize(block.data(), dataSize);
    }

    int32_t saveToStorage()
    {
        if (storage.save)
        {
            std::vector<uint8_t> block(static_cast<size_t>(getVariableSaveByteSize()));
            uint32_t size = serialize(block.data(), block.size());
            return (size && storage.save(block.data(), size)) ? static_cast<int32_t>(size) : 0;
        }
        if (getAutomaticSaveOffset() >= 0)return saveVariables(automaticSaveOffset);
        return 0;
    }

    int32_t loadFromStorage()
    {
        if (storage.load)
        {
            // Room for the variables registered now; a block saved with more of them is read up to that
            // size, and the variables it holds past it keep their values.
            std::vector<uint8_t> block(static_cast<size_t>(getVariableSaveByteSize()) + 512);
            uint32_t size = storage.load(block.data(), block.size());
            if (size == 0 || size > block.size())return -1;
            return deserialize(block.data(), size);
        }
        if (getAutomaticSaveOffset() >= 0)return loadVariables(automaticSaveOffset);
        return -1;
    }
}
