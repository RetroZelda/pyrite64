#pragma once

#include <vector>
#include <string>
#include <cstdint>

#include "debug/menu.h"   // contains MenuItemType

// TODO: Tie to __DEBUG via makefile
//#define DEBUG_MENU_ENABLED 1

#if DEBUG_MENU_ENABLED
    #define TWEAKABLE static
    #define TWEAKABLE_MEMBER_REF(Type) Type&
#else
    #define TWEAKABLE constexpr static
    #define TWEAKABLE_MEMBER_REF(Type) const Type
#endif

namespace P64::Debug::TweakableVars
{
    using MenuItemType = P64::Debug::MenuItemType;

    struct RegisteredDebugVar
    {
        uint32_t        pathHash;
        const char*     path;
        void*           ptr;
        MenuItemType    type;
        float           step = 1.0f;
    };

    class DebugRegistry
    {
    public:
        static DebugRegistry& Get()
        {
            static DebugRegistry instance;
            return instance;
        }

        std::vector<RegisteredDebugVar>& GetAllVars();
        const std::vector<RegisteredDebugVar>& GetAllVars() const;

        void Register(const char* path, void* ptr, MenuItemType type, float step = 1.0f);

    private:
        std::vector<RegisteredDebugVar> m_vars;
    };

    // Type → MenuItemType mapping (no X macro)
    template<typename T> MenuItemType GetMenuItemType();

    template<> inline MenuItemType GetMenuItemType<bool>()      { return MenuItemType::BOOL; }
    template<> inline MenuItemType GetMenuItemType<uint8_t>()   { return MenuItemType::U8; }
    template<> inline MenuItemType GetMenuItemType<uint16_t>()  { return MenuItemType::U16; }
    template<> inline MenuItemType GetMenuItemType<uint32_t>()  { return MenuItemType::U32; }
    template<> inline MenuItemType GetMenuItemType<float>()     { return MenuItemType::F32; }

    template<typename T>
    struct DebugRegistrar
    {
        DebugRegistrar(const char* path, T* varPtr, float stepSize = 1.0f)
        {
            DebugRegistry::Get().Register(path, varPtr, GetMenuItemType<T>(), stepSize);
        }
    };

    /**
     * @brief builds the debug menu hierarchy for all variables and returns the menu to be added into the overlay
     * 
     * Uses the new P64::Debug::Menu + fluent add() API and automatically creates nested submenus from | paths.
     * 
     * @return Menu object ready to get added into the overlay debug menu (call root.update() / root.draw()).
     */
    void buildMenu(const char* rootMenuName);

    /**
     * @brief Where the variables are kept while the console is off, supplied by the game.
     *
     * The variables are saved as one block of bytes when the debug overlay closes and loaded
     * when it opens. By default that block goes nowhere, unless enableAutomaticSaveVariables()
     * places it in the EEPROM. A game with its own save layout (SRAM, or EEPROM space it manages)
     * supplies both functions here instead, and then decides where the block lives.
     */
    struct Storage
    {
        /** Keep 'size' bytes. Returns false if they could not be kept. */
        bool (*save)(const void* data, uint32_t size){nullptr};
        /** Copy the kept block into 'data', at most 'maxSize' bytes. Returns how many were copied, 0 if none are kept. */
        uint32_t (*load)(void* data, uint32_t maxSize){nullptr};
    };

    /**
     * @brief Sends the variables to the game's storage instead of the EEPROM. Pass {} to remove it.
     */
    void setStorage(const Storage& storage);

    /**
     * @brief Saves the variables to the game's storage if one is set, otherwise to the EEPROM if
     * automatic saving is enabled. The overlay calls this when it closes.
     * @return bytes saved, 0 if nothing was saved
     */
    int32_t saveToStorage();

    /**
     * @brief Loads the variables from the game's storage if one is set, otherwise from the EEPROM if
     * automatic saving is enabled. The overlay calls this when it opens.
     * @return bytes read, or -1 if nothing usable was kept
     */
    int32_t loadFromStorage();

    /**
     * @brief Writes every registered variable into 'out' as one block (the format saved to EEPROM).
     * @return bytes written, or 0 if 'maxSize' is too small (see getVariableSaveByteSize)
     */
    uint32_t serialize(void* out, uint32_t maxSize);

    /**
     * @brief Reads a block made by serialize() back into the registered variables.
     * Variables the block does not name keep their values.
     * @return bytes read, or -1 if the block is not one serialize() made
     */
    int32_t deserialize(const void* data, uint32_t size);

    /**
     * @brief Enable or disable automatic saving of the variables to eeprom
     */
    int32_t enableAutomaticSaveVariables(bool enable, size_t desiredOffset);

    /**
     * @brief Get the offset into eeprom for automatic saving the variables
     */
    int32_t getAutomaticSaveOffset();

    /**
     * @brief Get the number of bytes the variables take when saved
     */
    int32_t getVariableSaveByteSize();

    /**
     * @brief Write variables into eeprom
     */
    int32_t saveVariables(size_t offset);

    /**
     * @brief Read variables from eeprom
     */
    int32_t loadVariables(size_t offset);
};

#if DEBUG_MENU_ENABLED
    #define REGISTER_TWEAKABLE_VAR_STEP(Type, Path, Name, DefaultValue, StepSize) \
        TWEAKABLE Type Name = (DefaultValue); \
        static P64::Debug::TweakableVars::DebugRegistrar<Type> debug_registrar_##Name(Path, &Name, static_cast<float>(StepSize));
#else
    #define REGISTER_TWEAKABLE_VAR_STEP(Type, Path, Name, DefaultValue, StepSize) \
        TWEAKABLE Type Name = (DefaultValue);
#endif

#define REGISTER_TWEAKABLE_VAR(Type, Path, Name, DefaultValue) \
        REGISTER_TWEAKABLE_VAR_STEP(Type, Path, Name, DefaultValue, static_cast<Type>(1))
