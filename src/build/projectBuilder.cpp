/**
* @copyright 2025 - Max Bebök
* @license MIT
*/
#include "eventBuilder.h"
#include "projectBuilder.h"

#include <filesystem>
#include <thread>
#include <algorithm>
#include "../utils/fs.h"
#include "../project/lists/projectLists.h"
#include "../utils/logger.h"
#include "../utils/proc.h"
#include "../utils/string.h"
#include "../utils/textureFormats.h"
#include "../context.h"
#include "romMetaBuilder.h"
#include "../project/scene/migration.h"
#include "../editor/imgui/notification.h"

namespace fs = std::filesystem;
using AT = Project::FileType;

namespace
{
  struct AssetBuilder
  {
    Build::BuildFunc func;
    const char* name;
  };

  constexpr auto assetBuilders = std::to_array<AssetBuilder>({
    {Build::buildT3DMAssets,    "3D Model"},
    {Build::buildFontAssets,    "Font"},
    {Build::buildTextureAssets, "Texture"},
    {Build::buildAudioAssets,   "Audio"},
    {Build::buildEmitterAssets, "Emitter"},
    {Build::buildDialogAssets,  "Dialog"}, // Fork: dialog trees (needs the script indices)
    // Canvas: code-gen only, must run before scripts so UISceneTypes.h is available
    {Build::buildCanvasAssets,  "Canvas"},
    // must be last: (@TODO: handle prefab referencing prefab, [not in the editor yet])
    {Build::buildPrefabAssets,  "Prefab"},
  });

  // Fork: project lists (E1 in the binder plan of 3 December 2026). Reads lists/*.yaml for the script
  // fields that pick from them, and writes src/p64/lists.h. A list that cannot be read stops the build.
  bool buildLists(Project::Project &project, Build::SceneCtx &ctx)
  {
    ctx.lists = Project::Lists::loadAll(project.getPath());
    auto errors = Project::Lists::checkAll(ctx.lists);
    for(const auto &error : errors) {
      Utils::Logger::log("Lists: " + error, Utils::Logger::LEVEL_ERROR);
    }
    fs::create_directories(fs::path{project.getPath()} / "src" / "p64");
    Utils::FS::saveTextFileIfChanged(project.getPath() + "/src/p64/lists.h", Project::Lists::generateHeader(ctx.lists));
    return errors.empty();
  }
}

void Build::SceneCtx::addAsset(const Project::AssetManagerEntry &entry)
{
  assetUUIDToIdx[entry.getUUID()] = assetList.size();
  if(entry.romPath.size() > 5) {
    auto outNameNoPrefix = entry.romPath.substr(5); // remove "rom:/"
    assetFileMap += "if(path == \"" + outNameNoPrefix + "\")return " + std::to_string(assetList.size()) + ";\n";
  }

  uint32_t flags = 0;
  if(entry.type == AT::FONT) {
    flags |= 0x01; // KEEP_LOADED
  }

  // the t3dm format stores no scale, so the runtime gets it from the asset table
  float vertexScale = 0.0f;
  if(entry.type == AT::MODEL_3D && entry.model.autoBaseScale > 0.0f) {
    vertexScale = 1.0f / entry.model.autoBaseScale;
  }

  assetList.push_back({entry.romPath, stringOffset, (uint32_t)entry.type, flags, vertexScale});
  stringOffset += entry.romPath.size() + 1;
}

bool Build::buildProject(const std::string &configPath)
{
  Project::Project project{configPath};
  auto path = project.getPath();

  // To build, all relevant project documents have to be at the current format.
  // Converting them rewrites project files, which only happens with the user's consent when the project is opened in the editor.
  // CLI Build fails with message prompting the user to open and migrate first.
  auto pending = Project::Migration::scanProject(project);
  if(!pending.empty())
  {
    auto msg = "Project contains " + Project::Migration::describe(pending) + " in an older format.\n"
      "Open the project in the Pyrite64 editor once to update them, then build again.";
    Utils::Logger::log(msg, Utils::Logger::LEVEL_ERROR);
    Editor::Noti::add(Editor::Noti::Type::ERROR, msg);
    return false;
  }

  Utils::Logger::log("Building project...");

  // Prefab-instance resolution (sceneBuilder, prefab-aware components) looks prefabs up
  // through the GLOBAL ctx.project. The editor sets that
  // when a project is opened, but a headless/CLI build does not, which would null-deref.
  // Point the global at the project being built for the duration of the build, restoring
  // any prior value on exit (e.g. when the editor itself triggers a build).
  Project::Project *prevGlobalProject = ctx.project;
  ctx.project = &project;
  struct GlobalProjectRestore {
    Project::Project *prev;
    ~GlobalProjectRestore() { ctx.project = prev; }
  } globalProjectRestore{prevGlobalProject};

  if(project.conf.pathN64Inst.empty())
  {
    // read N64_INST from environment
    char* n64InstEnv = getenv("N64_INST");
    if(n64InstEnv != nullptr) {
      project.conf.pathN64Inst = n64InstEnv;
    }
  // On Windows, fall back to pyrite64-sdk (autoinstaller location) if not explicitly set by the user. 
  #if defined(_WIN32)
    else {
      project.conf.pathN64Inst = "/pyrite64-sdk";
    }
  #endif
  } else {
  #if defined(_WIN32)
    //_putenv_s("N64_INST", project.conf.pathN64Inst.c_str());
  #else
    setenv("N64_INST", project.conf.pathN64Inst.c_str(), 0);
  #endif
  }

  #if defined(_WIN32)
    _putenv_s("N64_INST", project.conf.pathN64Inst.c_str());
    _putenv_s("MSYSTEM", "MINGW64");
    _putenv_s("PATH", "C:\\msys64\\mingw64\\bin;C:\\msys64\\usr\\bin");
  #endif

  auto fsPath = fs::absolute(fs::path{path} / "filesystem");
  auto fsDataPath = fs::absolute(fs::path{path} / "filesystem" / "p64");
  if (!fs::exists(fsDataPath)) {
    fs::create_directories(fsDataPath);
  }

  SceneCtx sceneCtx{};
  sceneCtx.toolchain.scan();
  sceneCtx.project = &project;

  // Global project config
  sceneCtx.files.push_back("filesystem/p64/conf");

  // Asset-Manager
  for (auto &typed : project.getAssets().getEntries()) {
    for (auto &entry : typed) {
      if (entry.conf.exclude || entry.type == Project::FileType::UNKNOWN
        || entry.type == Project::FileType::CODE_OBJ
        || entry.type == Project::FileType::CODE_GLOBAL
        || entry.type == Project::FileType::CANVAS  // code-gen only, no ROM binary
        || entry.type == Project::FileType::EDITOR_SCRIPT
      ) continue;
      sceneCtx.addAsset(entry);
    }
  }

  // Check if the ROM asset list changed (add/remove/rename/reorder/exclude/type). Asset indices
  // are baked into artifacts at build time — compiled code via assetTable.h ("..."_asset is
  // consteval!), .t3dm/.pf files — so any index shift must force those to rebuild.
  // Compare the UNSORTED list: an index is a position in assetList, so order changes
  // matter just as much as content changes. (sceneCtx.files can't be used here, it is
  // only populated later by the per-type asset builders.)
  {
    std::string fileStr{};
    for (auto &entry : sceneCtx.assetList) {
      fileStr += entry.path + ":" + std::to_string(entry.type);
      fileStr += '\n';
    }

    auto oldFileStr = Utils::FS::loadTextFile(fsDataPath / "fileList.txt");
    if(fileStr != oldFileStr)
    {
      // Delete only the mtime-gated outputs that embed asset indices so they rebuild.
      // Compiled code needs no clean: assetTable.h changes with the list, and the
      // Makefile's .d dependency tracking recompiles exactly the files including it.
      Utils::Logger::log("Asset list changed, clean asset dependencies");
      Utils::FS::delTypeRecursive(fsPath, ".t3dm");
      Utils::FS::delTypeRecursive(fsPath, ".pf");
      fs::remove_all(fsDataPath);
      fs::create_directories(fsDataPath);

      Utils::FS::saveTextFile(fsDataPath / "fileList.txt", fileStr);
    }
  }

  // User scripts
  auto userDirs = Utils::FS::scanDirs(path + "/src/user");
  std::string userCodeRules = "";
  for (const auto &dir : userDirs) {
    userCodeRules += "src += $(wildcard src/user/" + dir + "/*.cpp)\n";
  }

  if(!buildLists(project, sceneCtx)) {
    Utils::Logger::log("Lists build failed!", Utils::Logger::LEVEL_ERROR);
    return false;
  }

  if(!buildNodeGraphAssets(project, sceneCtx)) {
    Utils::Logger::log(std::string("Graph-Asset build failed!", Utils::Logger::LEVEL_ERROR));
    return false;
  }

  // Canvas codegen runs later (in the assetBuilders loop, so it can read the
  // script index map), but buildGlobalScripts needs to know up front whether any
  // canvas exists to reliably inject UI init/bindings (buildCanvasAssets sets this
  // too late on a clean build). Precompute it here; buildCanvasAssets re-sets the
  // same value idempotently.
  sceneCtx.hasCanvases = !project.getAssets().getTypeEntries(Project::FileType::CANVAS).empty();

  // Scripts
  buildGlobalScripts(project, sceneCtx);
  buildScripts(project, sceneCtx);
  Build::Events::begin(project, sceneCtx); // Fork: event graph

  // Scenes
  project.getScenes().reload();
  const auto &scenes = project.getScenes().getEntries();

  std::string sceneMapStr{};
  std::string sceneNameStr{};
  for (const auto &scene : scenes) {
    sceneMapStr += "if(path == \"" + scene.name + "\")return " + std::to_string(scene.id) + ";\n";
    sceneNameStr += "\"" + scene.name + "\",\n";
    try
    {
      buildScene(project, scene, sceneCtx);
    } catch(const std::exception &e)
    {
      auto msg = std::string("Scene build failed:\n") + e.what();
      Utils::Logger::log(msg, Utils::Logger::LEVEL_ERROR);
      Editor::Noti::add(Editor::Noti::Type::ERROR, msg);
      return false;
    }
  }

  auto sceneTableHeader = Utils::replaceAll(Utils::FS::loadTextFile("data/scripts/sceneTable.h"), {
    {"{{SCENE_MAP}}", sceneMapStr},
    {"{{SCENE_COUNT}}", std::to_string(scenes.size())}
  });
  Utils::FS::saveTextFileIfChanged(project.getPath() + "/src/p64/sceneTable.h", sceneTableHeader);

  Utils::FS::saveTextFileIfChanged(project.getPath() + "/src/p64/sceneTable.cpp",
    "#include \"sceneTable.h\"\n"
    "\n"
    "namespace P64::SceneManager {\n"
    "  const char* SCENE_NAMES["+std::to_string(scenes.size())+"] = {\n" + sceneNameStr + "};\n"
    "}\n"
  );


  for(auto &builder : assetBuilders)
  {
    if(!builder.func(project, sceneCtx)) {
      Utils::Logger::log(std::string(builder.name) + " Asset build failed!", Utils::Logger::LEVEL_ERROR);
      return false;
    }
  }

  // Fork: event graph. Every scene and prefab is written: check the bindings project-wide.
  if(!Build::Events::finish(project, sceneCtx)) {
    auto msg = std::string("Event bindings have errors, see the log");
    Utils::Logger::log(msg, Utils::Logger::LEVEL_ERROR);
    Editor::Noti::add(Editor::Noti::Type::ERROR, msg);
    return false;
  }

  // Fork: localization. The string tables, after every scene and prefab is written.
  if(!buildLocalization(project, sceneCtx)) {
    auto msg = std::string("Localization has errors, see the log");
    Utils::Logger::log(msg, Utils::Logger::LEVEL_ERROR);
    Editor::Noti::add(Editor::Noti::Type::ERROR, msg);
    return false;
  }

  auto assetTableCode = Utils::replaceAll(
    Utils::FS::loadTextFile("data/scripts/assetTable.h"),
    "{{ASSET_MAP}}", sceneCtx.assetFileMap
  );
  Utils::FS::saveTextFileIfChanged(project.getPath() + "/src/p64/assetTable.h", assetTableCode);

  // Asset table
  Utils::BinaryFile fileList{};
  fileList.write<uint32_t>(sceneCtx.assetList.size());
  uint32_t baseOffset = (sceneCtx.assetList.size() * sizeof(uint32_t)*3) + sizeof(uint32_t);
  for (auto &entry : sceneCtx.assetList) {
    fileList.write(baseOffset + entry.stringOffset);
    uint32_t ptr = entry.type << (32-4);
    ptr |= entry.flags << (32-8);
    fileList.write(ptr);
    fileList.write(entry.vertexScale);
  }
  for (auto &entry : sceneCtx.assetList) {
    fileList.writeChars(entry.path.c_str(), entry.path.size()+1);
  }
  fileList.writeToFile(fsDataPath / "a");

  // kep order stable to detect makefile changes
  auto filesSorted = sceneCtx.files;
  std::sort(filesSorted.begin(), filesSorted.end());

  // Makefile
  auto makefile = Utils::replaceAll(
    Utils::FS::loadTextFile("data/build/baseMakefile.mk"),
    {
      {"{{N64_INST}}",          project.conf.pathN64Inst},
      {"{{ROM_NAME}}",          project.conf.romName},
      {"{{PROJECT_NAME}}",      project.conf.name},
      {"{{ASSET_LIST}}",        Utils::join(filesSorted, " ")},
      {"{{USER_CODE_DIRS}}",    userCodeRules},
      {"{{ROM_HEADER_FLAGS}}",  buildRomHeaderFlags(project)},
      {"{{P64_SELF_PATH}}",     Utils::Proc::getSelfPath().string()},
      {"{{PROJECT_SELF_PATH}}", fs::absolute(configPath).string()},
    }
  );

  auto mkPath = fs::absolute(path) / "Makefile";
  Utils::FS::saveTextFile(mkPath, makefile);

  {
    Utils::BinaryFile f{};
    f.write<uint32_t>(project.conf.sceneIdOnBoot);
    f.write<uint32_t>(project.conf.sceneIdOnReset);
    for(uint32_t i=0; i<sceneCtx.autoLoadFontUUIDs.size(); ++i) {
      auto uuid = sceneCtx.autoLoadFontUUIDs[i];
      f.write<uint16_t>(uuid == 0 ? 0xFFFF : sceneCtx.assetUUIDToIdx[uuid]);
    }
    f.writeToFile(fsDataPath / "conf");
  }

  // Build
  bool success = sceneCtx.toolchain.runCmdSyncLogged("make -C \"" + path + "\" -j8");

  if(success) {
    Utils::Logger::log("Build done!");
  } else {
    Utils::Logger::log("Build failed!", Utils::Logger::LEVEL_ERROR);
  }
  return success;
}

bool Build::cleanProject(const Project::Project &project, const CleanArgs &args)
{
  Utils::Logger::log("Clean Project: " + project.getPath());
  fs::path projPath{project.getPath()};

  fs::remove(projPath / (project.conf.romName + ".z64"));

  if(args.assets) {
    fs::remove_all(projPath / "filesystem");
  }
  if(args.code) {
    fs::remove_all(projPath / "build");
  }
  if(args.engine) {
    fs::remove_all(projPath / "engine" / "build");
  }
  if(args.engineSrc) {
    fs::remove_all(projPath / "engine");
  }

  return true;
}


bool Build::assetBuildNeeded(const Project::AssetManagerEntry &asset, const fs::path &outPath)
{
  auto ageSrc = Utils::FS::getFileAge(asset.path);
  auto ageDst = Utils::FS::getFileAge(outPath);
  if(ageSrc < ageDst) {
    //Utils::Logger::log("Skipping Asset (up to date): " + asset.outPath);
    return false;
  }
  Utils::Logger::log("Building Asset: " + asset.path);
  return true;
}
