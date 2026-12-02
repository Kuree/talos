//===- NativeInputs.cpp - Direct source/native input classification -------===//

#include "NativeInputs.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/BinaryFormat/Magic.h"
#include "llvm/Object/COFF.h"
#include "llvm/Object/ELF.h"
#include "llvm/Object/MachO.h"
#include "llvm/Object/MachOUniversal.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/WithColor.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/Triple.h"

#if TALOS_HAS_DPI_LEAF_DECODER
#include "llvm/MC/MCAsmInfo.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCDisassembler/MCDisassembler.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCInstrInfo.h"
#include "llvm/MC/MCRegisterInfo.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/MCTargetOptions.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/TargetSelect.h"
#endif

#include <cctype>
#include <optional>
#include <string>
#include <system_error>

using namespace llvm;
using namespace mlir;

namespace talos::driver {
namespace {

void error(const Twine &message) {
  WithColor::error(errs(), "talos") << message << '\n';
}

bool isTextual(StringRef contents) {
  // SystemVerilog sources are byte streams in practice.  Accept ordinary
  // printable bytes and whitespace, including UTF-8/non-ASCII source text,
  // while rejecting the control bytes characteristic of unsupported binary
  // containers.  NUL is never meaningful in a source file.
  for (unsigned char byte : contents.bytes()) {
    if (byte == 0)
      return false;
    if (byte < 0x20 && byte != '\t' && byte != '\n' && byte != '\r' &&
        byte != '\f')
      return false;
  }
  return true;
}

struct ELFSharedObject {
  std::optional<std::string> soname;
  bool hasVPIStartup = false;
};

/// Reads a shared object's DT_SONAME and whether its dynamic symbol table
/// defines `vlog_startup_routines` (IEEE 1800-2023 36.9.1), without loading it:
/// a VPI application leaves the vpi_* routines undefined for the simulator to
/// provide, so the compiler's own process cannot load one bound immediately.
/// Both come from the dynamic segment, as the loader sees them, so a library
/// without section headers is read too.
Expected<ELFSharedObject> readELFSharedObject(StringRef path) {
  using ELFT = object::ELF64LE;
  ErrorOr<std::unique_ptr<MemoryBuffer>> buffer = MemoryBuffer::getFile(path);
  if (!buffer)
    return errorCodeToError(buffer.getError());
  Expected<object::ELFFile<ELFT>> elf =
      object::ELFFile<ELFT>::create((*buffer)->getBuffer());
  if (!elf)
    return elf.takeError();
  Triple targetTriple(TALOS_NATIVE_TARGET_TRIPLE);
  // ELF64LE covers every Linux target in the pinned LLVM distribution.
  if (elf->getHeader().e_machine !=
      ELF::convertArchNameToEMachine(targetTriple.getArchName()))
    return createStringError(inconvertibleErrorCode(),
                             "ELF shared object is not for the native target");
  Expected<object::ELFFile<ELFT>::Elf_Dyn_Range> entries =
      elf->dynamicEntries();
  if (!entries)
    return entries.takeError();
  std::optional<uint64_t> sonameOffset, stringsAddress, stringsSize,
      symbolsAddress;
  for (const ELFT::Dyn &entry : *entries) {
    if (entry.d_tag == ELF::DT_NULL)
      break;
    if (entry.d_tag == ELF::DT_SONAME)
      sonameOffset = entry.getVal();
    else if (entry.d_tag == ELF::DT_STRTAB)
      stringsAddress = entry.getPtr();
    else if (entry.d_tag == ELF::DT_STRSZ)
      stringsSize = entry.getVal();
    else if (entry.d_tag == ELF::DT_SYMTAB)
      symbolsAddress = entry.getPtr();
  }
  ELFSharedObject result;
  if (!sonameOffset && !symbolsAddress)
    return result;
  StringRef contents = (*buffer)->getBuffer();
  auto mapped = [&](uint64_t address, uint64_t size,
                    StringRef what) -> Expected<const char *> {
    Expected<const uint8_t *> pointer = elf->toMappedAddr(address);
    if (!pointer)
      return pointer.takeError();
    const char *begin = reinterpret_cast<const char *>(*pointer);
    if (begin < contents.begin() || begin > contents.end() ||
        size > static_cast<uint64_t>(contents.end() - begin))
      return createStringError(inconvertibleErrorCode(),
                               Twine(what) + " extends past the end of file");
    return begin;
  };
  if (!stringsAddress || !stringsSize)
    return createStringError(inconvertibleErrorCode(),
                             "dynamic section has no string table");
  Expected<const char *> stringsBegin =
      mapped(*stringsAddress, *stringsSize, "dynamic string table");
  if (!stringsBegin)
    return stringsBegin.takeError();
  StringRef strings(*stringsBegin, *stringsSize);
  auto stringAt = [&](uint64_t offset, StringRef what) -> Expected<StringRef> {
    if (offset >= strings.size())
      return createStringError(inconvertibleErrorCode(),
                               Twine(what) + " has an invalid string offset");
    StringRef tail = strings.drop_front(offset);
    size_t terminator = tail.find('\0');
    if (terminator == StringRef::npos)
      return createStringError(inconvertibleErrorCode(),
                               Twine(what) + " is not NUL terminated");
    return tail.take_front(terminator);
  };
  if (sonameOffset) {
    Expected<StringRef> soname = stringAt(*sonameOffset, "DT_SONAME");
    if (!soname)
      return soname.takeError();
    result.soname = soname->str();
  }
  if (!symbolsAddress)
    return result;
  // getDynSymtabSize divides by the .dynsym entry size without checking it.
  Expected<object::ELFFile<ELFT>::Elf_Shdr_Range> sections = elf->sections();
  if (!sections)
    return sections.takeError();
  for (const ELFT::Shdr &section : *sections)
    if (section.sh_type == ELF::SHT_DYNSYM &&
        section.sh_entsize != sizeof(ELFT::Sym))
      return createStringError(inconvertibleErrorCode(),
                               "dynamic symbol table has an invalid entry size");
  Expected<uint64_t> symbolCount = elf->getDynSymtabSize();
  if (!symbolCount)
    return symbolCount.takeError();
  if (*symbolCount > contents.size() / sizeof(ELFT::Sym))
    return createStringError(inconvertibleErrorCode(),
                             "dynamic symbol table is larger than the file");
  Expected<const char *> symbolsBegin =
      mapped(*symbolsAddress, *symbolCount * sizeof(ELFT::Sym),
             "dynamic symbol table");
  if (!symbolsBegin)
    return symbolsBegin.takeError();
  ArrayRef<ELFT::Sym> symbols(
      reinterpret_cast<const ELFT::Sym *>(*symbolsBegin), *symbolCount);
  for (const ELFT::Sym &symbol : symbols) {
    if (symbol.isUndefined() || symbol.getBinding() == ELF::STB_LOCAL)
      continue;
    Expected<StringRef> name = stringAt(symbol.st_name, "dynamic symbol name");
    if (!name)
      return name.takeError();
    result.hasVPIStartup |= *name == "vlog_startup_routines";
  }
  return result;
}

// Universal files are linked through their native slice, which may be an
// object, an archive, or a dylib.
Expected<file_magic> identifyUniversalSlice(StringRef path) {
  auto buffer = MemoryBuffer::getFile(path);
  if (!buffer)
    return errorCodeToError(buffer.getError());
  auto universal =
      object::MachOUniversalBinary::create((*buffer)->getMemBufferRef());
  if (!universal)
    return universal.takeError();
  auto slice = (*universal)->getObjectForArch("arm64");
  if (!slice)
    return slice.takeError();
  StringRef contents = (*buffer)->getBuffer();
  if (slice->getOffset() > contents.size() ||
      slice->getSize() > contents.size() - slice->getOffset())
    return createStringError(inconvertibleErrorCode(),
                             "universal arm64 slice is truncated");
  return identify_magic(contents.substr(slice->getOffset(), slice->getSize()));
}

struct MachODylib {
  std::string installName;
  // Undefined symbols left for the simulator image to provide at load time.
  std::vector<std::string> hostImports;
  bool flatNamespace = false;
  bool hasVPIStartup = false;
};

Expected<MachODylib> readMachODylib(StringRef path) {
  auto buffer = MemoryBuffer::getFile(path);
  if (!buffer)
    return errorCodeToError(buffer.getError());
  auto binary = object::createBinary((*buffer)->getMemBufferRef());
  if (!binary)
    return binary.takeError();
  std::unique_ptr<object::MachOObjectFile> slice;
  auto *macho = dyn_cast<object::MachOObjectFile>(binary->get());
  if (auto *universal = dyn_cast<object::MachOUniversalBinary>(binary->get())) {
    auto selected = universal->getMachOObjectForArch("arm64");
    if (!selected)
      return selected.takeError();
    slice = std::move(*selected);
    macho = slice.get();
  }
  if (!macho || !macho->is64Bit() ||
      macho->getArch() != Triple(TALOS_NATIVE_TARGET_TRIPLE).getArch() ||
      macho->getHeader64().cpusubtype != MachO::CPU_SUBTYPE_ARM64_ALL)
    return createStringError(
        inconvertibleErrorCode(),
        "Mach-O library is not for the native ARM64 target");
  if (macho->getHeader64().filetype != MachO::MH_DYLIB)
    return createStringError(inconvertibleErrorCode(),
                             "Mach-O input is not a dynamic library");
  MachODylib result;
  // Inspect the export trie rather than dlopen: a DPI/VPI library may import
  // simulator symbols that only the generated executable will provide.
  Error exportError = Error::success();
  for (const object::ExportEntry &entry : macho->exports(exportError))
    result.hasVPIStartup |= entry.name() == "_vlog_startup_routines";
  if (exportError)
    return std::move(exportError);
  // A two-level image marks the imports it expects from its host with the
  // dynamic-lookup ordinal. Weak imports are optional and may stay unbound.
  result.flatNamespace = !(macho->getHeader64().flags & MachO::MH_TWOLEVEL);
  if (!result.flatNamespace) {
    for (const object::SymbolRef &symbol : macho->symbols()) {
      MachO::nlist_64 entry =
          macho->getSymbol64TableEntry(symbol.getRawDataRefImpl());
      if ((entry.n_type & MachO::N_STAB) ||
          (entry.n_type & MachO::N_TYPE) != MachO::N_UNDF ||
          !(entry.n_type & MachO::N_EXT) || entry.n_value != 0 ||
          (entry.n_desc & MachO::N_WEAK_REF) ||
          MachO::GET_LIBRARY_ORDINAL(entry.n_desc) !=
              MachO::DYNAMIC_LOOKUP_ORDINAL)
        continue;
      Expected<StringRef> name = symbol.getName();
      if (!name)
        return name.takeError();
      result.hostImports.push_back(name->str());
    }
  }
  for (const auto &command : macho->load_commands()) {
    if (command.C.cmd != MachO::LC_ID_DYLIB)
      continue;
    auto dylib = macho->getDylibIDLoadCommand(command);
    if (dylib.dylib.name < sizeof(MachO::dylib_command) ||
        dylib.dylib.name >= command.C.cmdsize)
      break;
    StringRef name(command.Ptr + dylib.dylib.name,
                   command.C.cmdsize - dylib.dylib.name);
    size_t end = name.find('\0');
    if (end == StringRef::npos || end == 0)
      break;
    result.installName = name.take_front(end).str();
    return std::move(result);
  }
  return createStringError(
      inconvertibleErrorCode(),
      "Mach-O library has no valid LC_ID_DYLIB install name");
}

LogicalResult classifySharedLibrary(StringRef suppliedPath, file_magic magic,
                                    StringRef vpiMode,
                                    StringSet<> &canonicalPaths,
                                    DenseSet<sys::fs::UniqueID> &uniqueFiles,
                                    StringMap<std::string> &loaderIdentities,
                                    ClassifiedInputs &result) {
  SmallString<256> canonical;
  if (std::error_code ec = sys::fs::real_path(suppliedPath, canonical)) {
    error(Twine("could not resolve shared library '") + suppliedPath +
          "': " + ec.message());
    return failure();
  }
  if (!canonicalPaths.insert(canonical).second)
    return success();
  sys::fs::UniqueID uniqueID;
  if (std::error_code ec = sys::fs::getUniqueID(canonical, uniqueID)) {
    error(Twine("could not identify shared library '") + suppliedPath +
          "': " + ec.message());
    return failure();
  }
  if (!uniqueFiles.insert(uniqueID).second)
    return success();

  const bool coff = magic == file_magic::pecoff_executable;
  const bool macho = magic == file_magic::macho_dynamically_linked_shared_lib ||
                     magic == file_magic::macho_universal_binary;
  std::optional<std::string> embeddedName;
  bool hasVPIStartup = false;
  std::vector<std::string> hostImports;
  bool flatNamespace = false;
  if (coff) {
    auto buffer = MemoryBuffer::getFile(canonical);
    if (!buffer) {
      error(Twine("could not read DLL '") + suppliedPath +
            "': " + buffer.getError().message());
      return failure();
    }
    auto object = object::COFFObjectFile::create((*buffer)->getMemBufferRef());
    if (!object) {
      error(Twine("could not inspect DLL '") + suppliedPath +
            "': " + toString(object.takeError()));
      return failure();
    }
    if (!((*object)->getCharacteristics() & COFF::IMAGE_FILE_DLL)) {
      error(Twine("PE executable input is not linkable: '") + suppliedPath +
            "'");
      return failure();
    }
    Triple target(TALOS_NATIVE_TARGET_TRIPLE);
    // ARM64EC and ARM64X use a hybrid ABI, distinct from native ARM64.
    if (!(*object)->is64() || (*object)->getArch() != target.getArch() ||
        (*object)->getMachine() == COFF::IMAGE_FILE_MACHINE_ARM64EC ||
        (*object)->getMachine() == COFF::IMAGE_FILE_MACHINE_ARM64X) {
      error(Twine("DLL is not for the native Windows target '") + target.str() +
            "': '" + suppliedPath + "'");
      return failure();
    }
    for (const object::ExportDirectoryEntryRef &entry :
         (*object)->export_directories()) {
      StringRef name;
      if (Error ec = entry.getSymbolName(name)) {
        error(Twine("could not inspect DLL exports: ") +
              toString(std::move(ec)));
        return failure();
      }
      hasVPIStartup |= name == "vlog_startup_routines";
    }
  } else if (macho) {
    Expected<MachODylib> dylib = readMachODylib(canonical);
    if (!dylib) {
      error(Twine("could not inspect dylib '") + suppliedPath +
            "': " + toString(dylib.takeError()));
      return failure();
    }
    // dyld resolves a relative install name against the working directory,
    // and the executable cannot rename it without invalidating its signature.
    if (!StringRef(dylib->installName).starts_with("/") &&
        !StringRef(dylib->installName).starts_with("@")) {
      error(Twine("dylib '") + suppliedPath + "' has relative install name '" +
            dylib->installName + "'; relink it with -install_name @rpath/" +
            sys::path::filename(dylib->installName));
      return failure();
    }
    embeddedName = std::move(dylib->installName);
    hostImports = std::move(dylib->hostImports);
    flatNamespace = dylib->flatNamespace;
    hasVPIStartup = dylib->hasVPIStartup;
  } else {
    Expected<ELFSharedObject> shared = readELFSharedObject(canonical);
    if (!shared) {
      error(Twine("could not inspect shared library '") + suppliedPath +
            "': " + toString(shared.takeError()));
      return failure();
    }
    if (shared->soname && shared->soname->empty()) {
      error(Twine("shared library '") + suppliedPath +
            "' has an empty DT_SONAME");
      return failure();
    }
    if (shared->soname && shared->soname->find('/') != std::string::npos) {
      error(Twine("shared library '") + suppliedPath +
            "' has a DT_SONAME containing '/'");
      return failure();
    }
    embeddedName = std::move(shared->soname);
    hasVPIStartup = shared->hasVPIStartup;
  }

  SmallString<256> parent(sys::path::parent_path(suppliedPath));
  sys::path::remove_dots(parent, true);
  std::string basename = sys::path::filename(suppliedPath).str();
  if (basename.empty()) {
    error(Twine("shared library input has no basename: '") + suppliedPath +
          "'");
    return failure();
  }
  // Windows DLL dependencies are staged beside the executable and loaded by
  // basename. ELF retains its supplied directory through the native runpath.
  std::string loaderName = embeddedName.value_or(basename);
  std::string identityName = coff ? StringRef(basename).lower() : loaderName;
  auto identity = loaderIdentities.try_emplace(identityName, canonical.str());
  if (!identity.second && identity.first->second != canonical) {
    error(Twine("shared libraries '") + identity.first->second + "' and '" +
          suppliedPath + "' have duplicate runtime loader identity '" +
          identityName + "'");
    return failure();
  }

  if (hasVPIStartup && vpiMode == "off") {
    error(Twine("shared library '") + suppliedPath +
          "' exports vlog_startup_routines but --vpi=off");
    return failure();
  }

  SharedLibraryInput input;
  input.canonicalPath = canonical.str().str();
  input.suppliedDirectory = parent.str().str();
  if (input.suppliedDirectory.empty())
    input.suppliedDirectory = ".";
  input.basename = std::move(basename);
  input.loaderName = std::move(loaderName);
  input.hasEmbeddedLoaderIdentity = embeddedName.has_value();
  input.hasVPIStartup = hasVPIStartup;
  input.hostImports = std::move(hostImports);
  input.flatNamespace = flatNamespace;
  input.suppliedPathWasAbsolute = sys::path::is_absolute(suppliedPath);
  result.sharedLibraries.push_back(std::move(input));
  result.nativeLinkInputs.push_back({NativeLinkInput::Kind::SharedLibrary,
                                     {},
                                     result.sharedLibraries.size() - 1});
  return success();
}

} // namespace

#if TALOS_HAS_DPI_LEAF_DECODER
// The absence of a VPI relocation alone is insufficient: a DPI routine can
// call a function pointer, an export, or the dynamic loader. Recognize
// register-only leaf implementations. More involved foreign code keeps VPI.
static bool isRegisterLeaf(ArrayRef<uint8_t> bytes,
                           const MCDisassembler &decoder,
                           const MCInstrInfo &info,
                           const MCRegisterInfo &regs) {
  while (!bytes.empty()) {
    MCInst inst;
    uint64_t size = 0;
    if (decoder.getInstruction(inst, size, bytes, 0, nulls()) !=
            MCDisassembler::Success ||
        !size || size > bytes.size())
      return false;
    bytes = bytes.drop_front(size);
    const MCInstrDesc &desc = info.get(inst.getOpcode());
    if (desc.isReturn()) {
      // Only an ordinary C ABI return can end a leaf. An exception return
      // or an indirect transfer through an argument may reach other code.
      StringRef opcode = info.getName(inst.getOpcode());
      if (opcode != "RET" && opcode != "RET64")
        return false;
      for (const MCOperand &operand : inst)
        if (operand.isReg() && operand.getReg() != regs.getRARegister())
          return false;
      return bytes.empty();
    }
    // A sequence that changes SP can feed a computed address to x86 RET.
    auto changesSP = [&](MCRegister reg) {
      if (!reg)
        return false;
      StringRef name = regs.getName(reg);
      return name == "RSP" || name == "ESP" || name == "SP" || name == "SPL" ||
             name == "WSP";
    };
    for (const MCOperand &op :
         ArrayRef(inst.begin(), inst.end()).take_front(desc.getNumDefs()))
      if (op.isReg() && changesSP(op.getReg()))
        return false;
    if (llvm::any_of(desc.implicit_defs(), changesSP) ||
        desc.mayAffectControlFlow(inst, regs) || desc.mayLoad() ||
        desc.mayStore() || desc.hasUnmodeledSideEffects() || desc.isTrap() ||
        (regs.getRARegister() &&
         desc.hasDefOfPhysReg(inst, regs.getRARegister(), regs)))
      return false;
  }
  return false;
}

static Expected<bool>
collectLeafImports(StringRef path, const StringSet<> &imports,
                   StringSet<> &defined, const MCDisassembler &decoder,
                   const MCInstrInfo &info, const MCRegisterInfo &regs,
                   const Triple &triple) {
  auto buffer = MemoryBuffer::getFile(path);
  if (!buffer)
    return false;
  if (identify_magic((*buffer)->getBuffer()) != file_magic::elf_relocatable)
    return false;
  auto elf = object::ELFFile<object::ELF64LE>::create((*buffer)->getBuffer());
  if (!elf)
    return elf.takeError();
  if (elf->getHeader().e_type != ELF::ET_REL ||
      elf->getHeader().e_machine !=
          ELF::convertArchNameToEMachine(triple.getArchName()))
    return false;
  auto sections = elf->sections();
  if (!sections)
    return sections.takeError();
  for (const auto &section : *sections) {
    if (section.sh_flags & ELF::SHF_ALLOC) {
      // Exclude constructors, destructors, loader hooks and other sections
      // with an execution contract beyond calling the named DPI entries.
      auto name = elf->getSectionName(section);
      if (!name)
        return name.takeError();
      if (section.sh_type != ELF::SHT_PROGBITS &&
          section.sh_type != ELF::SHT_NOBITS &&
          section.sh_type != ELF::SHT_X86_64_UNWIND)
        return false;
      if (!name->starts_with(".text") && !name->starts_with(".rodata") &&
          !name->starts_with(".data") && !name->starts_with(".bss") &&
          *name != ".eh_frame")
        return false;
    }
    if ((section.sh_type == ELF::SHT_REL || section.sh_type == ELF::SHT_RELA) &&
        (section.sh_info >= sections->size() ||
         ((*sections)[section.sh_info].sh_flags & ELF::SHF_EXECINSTR)))
      return false;
    if (section.sh_type != ELF::SHT_SYMTAB)
      continue;
    auto symbols = elf->symbols(&section);
    if (!symbols)
      return symbols.takeError();
    auto strings = elf->getStringTableForSymtab(section);
    if (!strings)
      return strings.takeError();
    if (symbols->empty())
      return false;
    for (const auto &symbol : symbols->drop_front()) {
      if (symbol.getType() == ELF::STT_GNU_IFUNC)
        return false;
      if (!symbol.isExternal())
        continue;
      if (symbol.getBinding() != ELF::STB_GLOBAL ||
          symbol.getType() != ELF::STT_FUNC ||
          symbol.st_shndx >= sections->size())
        return false;
      auto name = symbol.getName(*strings);
      if (!name)
        return name.takeError();
      if (!imports.contains(*name) || !defined.insert(*name).second)
        return false;
      const auto &code = (*sections)[symbol.st_shndx];
      if (!(code.sh_flags & ELF::SHF_EXECINSTR))
        return false;
      auto contents = elf->getSectionContents(code);
      if (!contents)
        return contents.takeError();
      if (symbol.st_value > contents->size() ||
          symbol.st_size > contents->size() - symbol.st_value ||
          !isRegisterLeaf(contents->slice(symbol.st_value, symbol.st_size),
                          decoder, info, regs))
        return false;
    }
  }
  return true;
}
#endif

bool mayHaveVPIReader(const ClassifiedInputs &inputs,
                      const StringSet<> &dpiImports) {
  if (!inputs.sharedLibraries.empty())
    return true;
  if (inputs.nativeLinkInputs.empty())
    return !dpiImports.empty();
#if TALOS_HAS_DPI_LEAF_DECODER
  Triple triple(TALOS_NATIVE_TARGET_TRIPLE);
  if (!triple.isOSBinFormatELF() ||
      (triple.getArch() != Triple::aarch64 &&
       triple.getArch() != Triple::x86_64) ||
      dpiImports.empty() || InitializeNativeTarget() ||
      InitializeNativeTargetDisassembler())
    return true;
  std::string diagnostic;
  const Target *target = TargetRegistry::lookupTarget(triple, diagnostic);
  if (!target)
    return true;
  std::unique_ptr<MCRegisterInfo> regs(target->createMCRegInfo(triple));
  std::unique_ptr<MCSubtargetInfo> cpu(
      target->createMCSubtargetInfo(triple, "", ""));
  std::unique_ptr<MCInstrInfo> info(target->createMCInstrInfo());
  if (!regs || !cpu || !info)
    return true;
  MCTargetOptions options;
  std::unique_ptr<MCAsmInfo> assembly(
      target->createMCAsmInfo(*regs, triple, options));
  if (!assembly)
    return true;
  MCContext context(triple, *assembly, *regs, *cpu);
  std::unique_ptr<MCDisassembler> decoder(
      target->createMCDisassembler(*cpu, context));
  if (!decoder)
    return true;
  StringSet<> defined;
  for (const auto &input : inputs.nativeLinkInputs) {
    auto known = collectLeafImports(input.path, dpiImports, defined, *decoder,
                                    *info, *regs, triple);
    if (!known) {
      consumeError(known.takeError());
      return true;
    }
    if (!*known)
      return true;
  }
  return defined.size() != dpiImports.size();
#else
  return true;
#endif
}

// The registered native backend links one object format. Native inputs in
// the other format are rejected like any other unsupported binary.
bool matchesNativeObjectFormat(file_magic magic) {
  static const Triple target(TALOS_NATIVE_TARGET_TRIPLE);
  switch (magic) {
  case file_magic::elf_relocatable:
  case file_magic::elf_shared_object:
  case file_magic::elf_executable:
    return target.isOSBinFormatELF();
  case file_magic::coff_object:
  case file_magic::coff_import_library:
  case file_magic::pecoff_executable:
    return target.isOSBinFormatCOFF();
  case file_magic::macho_object:
  case file_magic::macho_executable:
  case file_magic::macho_dynamically_linked_shared_lib:
  case file_magic::macho_universal_binary:
    return target.isOSBinFormatMachO();
  default:
    return true;
  }
}

LogicalResult classifyDirectInputs(ArrayRef<std::string> inputs,
                                   bool nativeInputsAllowed, StringRef vpiMode,
                                   ClassifiedInputs &result) {
  StringSet<> canonicalSharedLibraries;
  DenseSet<sys::fs::UniqueID> uniqueSharedLibraries;
  StringMap<std::string> loaderIdentities;
  for (const std::string &input : inputs) {
    if (input == "-") {
      result.systemVerilog.push_back(input);
      continue;
    }
    file_magic magic;
    if (std::error_code ec = identify_magic(input, magic)) {
      error(Twine("could not inspect input '") + input + "': " + ec.message());
      return failure();
    }
    if (!matchesNativeObjectFormat(magic)) {
      error(Twine("unsupported binary input format for '") + input + "'");
      return failure();
    }
    file_magic linkMagic = magic;
    if (magic == file_magic::macho_universal_binary) {
      Expected<file_magic> slice = identifyUniversalSlice(input);
      if (!slice) {
        error(Twine("could not inspect universal binary '") + input +
              "': " + toString(slice.takeError()));
        return failure();
      }
      linkMagic = *slice;
    }
    bool native = false;
    switch (linkMagic) {
    case file_magic::unknown: {
      ErrorOr<std::unique_ptr<MemoryBuffer>> buffer =
          MemoryBuffer::getFile(input);
      if (!buffer) {
        error(Twine("could not read input '") + input +
              "': " + buffer.getError().message());
        return failure();
      }
      if (!isTextual((*buffer)->getBuffer())) {
        error(Twine("unsupported binary input format for '") + input + "'");
        return failure();
      }
      result.systemVerilog.push_back(input);
      continue;
    }
    case file_magic::elf_relocatable:
    case file_magic::coff_object:
    case file_magic::coff_import_library:
    case file_magic::macho_object:
    case file_magic::bitcode:
    case file_magic::archive:
      native = true;
      break;
    case file_magic::elf_shared_object:
    case file_magic::pecoff_executable:
    case file_magic::macho_dynamically_linked_shared_lib:
      native = true;
      if (!nativeInputsAllowed) {
        error(Twine("native input '") + input +
              "' is only valid when linking a final executable");
        return failure();
      }
      if (failed(classifySharedLibrary(
              input, magic, vpiMode, canonicalSharedLibraries,
              uniqueSharedLibraries, loaderIdentities, result)))
        return failure();
      continue;
    case file_magic::elf_executable:
      error(Twine("ELF executable input is not linkable: '") + input + "'");
      return failure();
    case file_magic::macho_executable:
      error(Twine("Mach-O executable input is not linkable: '") + input + "'");
      return failure();
    default:
      error(Twine("unsupported binary input format for '") + input + "'");
      return failure();
    }
    if (native) {
      if (!nativeInputsAllowed) {
        error(Twine("native input '") + input +
              "' is only valid when linking a final executable");
        return failure();
      }
      result.nativeLinkInputs.push_back(
          {NativeLinkInput::Kind::File, input, 0});
    }
  }
  return success();
}

} // namespace talos::driver
