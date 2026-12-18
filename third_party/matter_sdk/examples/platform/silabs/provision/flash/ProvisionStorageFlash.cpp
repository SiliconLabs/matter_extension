/*
 *    Copyright (c) 2024 Project CHIP Authors
 *    All rights reserved.
 *
 *    Licensed under the Apache License, Version 2.0 (the "License");
 *    you may not use this file except in compliance with the License.
 *    You may obtain a copy of the License at
 *
 *        http://www.apache.org/licenses/LICENSE-2.0
 *
 *    Unless required by applicable law or agreed to in writing, software
 *    distributed under the License is distributed on an "AS IS" BASIS,
 *    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *    See the License for the specific language governing permissions and
 *    limitations under the License.
 */
#include <provision/flash/ProvisionStorageFlash.h>

#include <headers/ProvisionEncoder.h>
#include <lib/core/CHIPEncoding.h>
#include <lib/support/CodeUtils.h>
#include <lib/support/logging/CHIPLogging.h>
#include <platform/CHIPDeviceError.h>

#include <cstring>

#if SLI_SI91X_MCU_INTERFACE
#define FLASH_ERASE 1
#define FLASH_WRITE 0
#define NWP_FLASH_ADDRESS (0x0000000)
#define NWP_FLASH_MAX_SIZE (20 * 1024) // Si917 NWP common flash: 5 x 4 KB sectors.
#include <sl_status.h>
extern "C" {
#include <sl_net.h>
#include <sl_net_constants.h>
#include <sl_si91x_driver.h>
#include <sl_wifi_device.h>
}
#else
#include <em_msc.h>
extern uint8_t linker_nvm_end[];
#endif

#ifndef SL_MATTER_PROVISION_FLASH_PAGE_COUNT
#if SLI_SI91X_MCU_INTERFACE
#define SL_MATTER_PROVISION_FLASH_PAGE_COUNT 4
#else
#define SL_MATTER_PROVISION_FLASH_PAGE_COUNT 1
#endif
#endif

namespace {
constexpr size_t kPageSize           = FLASH_PAGE_SIZE;
constexpr size_t kPageCount          = SL_MATTER_PROVISION_FLASH_PAGE_COUNT;
constexpr size_t kStorageSize        = kPageCount * kPageSize;
constexpr size_t kMaxBinaryValue     = 2048; // Must cover CustomStorage binary caps (payloads up to 2048 bytes).
constexpr size_t kArgumentBufferSize = 2 * sizeof(uint16_t) + kMaxBinaryValue;

static_assert(kPageCount >= 1, "Provision flash page count must be at least 1");
// DecodeTotal treats 0xFFFF as the erased-page sentinel; per-page totals must stay below that.
static_assert(kPageSize < 0xFFFF, "Provision flash page must fit in a uint16_t total");
#if SLI_SI91X_MCU_INTERFACE
static_assert(kStorageSize <= NWP_FLASH_MAX_SIZE, "Provision flash storage exceeds Si917 NWP common flash");
#endif
} // namespace

namespace chip {
namespace DeviceLayer {
namespace Silabs {
namespace Provision {
namespace Flash {

#if SLI_SI91X_MCU_INTERFACE
static uint8_t * sReadOnlyPage = reinterpret_cast<uint8_t *>(NWP_FLASH_ADDRESS);
#else
static uint8_t * sReadOnlyPage = reinterpret_cast<uint8_t *>(linker_nvm_end);
#endif // SLI_SI91X_MCU_INTERFACE
uint8_t sTemporaryPage[kPageSize] = { 0 };
uint8_t * sActivePage             = sReadOnlyPage;
size_t sActivePageIndex           = 0;
bool sInitialized                 = false;
bool sDirty                       = false;

uint8_t * PageAddress(size_t index);
CHIP_ERROR LoadPage(size_t index);
CHIP_ERROR RemoveEntry(uint8_t * page, uint16_t total, const Encoding::Version2::Argument & found);
CHIP_ERROR AppendEntry(uint8_t * page, Encoding::Buffer & in);
CHIP_ERROR UpdateEntry(uint8_t * page, Encoding::Buffer & in, uint16_t total, const Encoding::Version2::Argument & found);
CHIP_ERROR FindOnPage(uint16_t id, Encoding::Version2::Argument & found, uint16_t & total);
CHIP_ERROR PageHasRoom(size_t index, size_t needed, bool & has_room, uint16_t & total, bool & needs_format);
CHIP_ERROR Commit();

// Lazily loads page 0 via LoadPage(0) if storage has not been initialized yet (e.g. after
// boot or after SetCredentialsBaseAddress() invalidates the cache). Called by Initialize(),
// Set(), and Get().
CHIP_ERROR EnsureInitialized()
{
    if (sInitialized)
    {
        return CHIP_NO_ERROR;
    }
    return LoadPage(0);
}

// Reads the 2-byte used-byte total at the start of a page and bounds `reader.pIn` to it.
// An erased page starts with 0xFFFF, which is normalized to sizeof(uint16_t) (empty page).
// Used by FindOnPage(), PageHasRoom(), AppendEntry(), and Get().
CHIP_ERROR DecodeTotal(Encoding::Buffer & reader, uint16_t & total)
{
    uint16_t sz = 0;
    ReturnErrorOnFailure(reader.Get(sz));
    total      = (0xffff == sz) ? sizeof(uint16_t) : sz;
    reader.pIn = reader.pBegin + total;
    VerifyOrReturnError((total >= sizeof(uint16_t)) && (reader.pIn <= reader.pEnd), CHIP_ERROR_INTERNAL,
                        ChipLogError(DeviceLayer, "Invalid page, or corrupted data"));
    return CHIP_NO_ERROR;
}

// Prepares the active page for in-RAM mutation in `sTemporaryPage` and marks it dirty so
// Commit() (or a subsequent LoadPage() switch) will erase and write it back to flash.
// On memory-mapped platforms, copies the flash page into `sTemporaryPage` on first write.
// Called by Set() before RemoveEntry(), AppendEntry(), or UpdateEntry().
CHIP_ERROR ActivateWrite(uint8_t *& active)
{
#if !(SLI_SI91X_MCU_INTERFACE)
    if (sActivePage != sTemporaryPage)
    {
        memcpy(sTemporaryPage, sActivePage, kPageSize);
    }
#endif
    active = sActivePage = sTemporaryPage;
    sDirty               = true;
    return CHIP_NO_ERROR;
}

// Core write path shared by all typed Set() overloads. Scans pages [0..kPageCount-1] via
// LoadPage() + FindOnPage():
// - If `id` exists, updates it via UpdateEntry(); if a size increase overflows that page,
//   finds another page with PageHasRoom() and moves it via AppendEntry() (committed before
//   removal) + RemoveEntry().
// - Otherwise, appends it to the first page with room via AppendEntry().
CHIP_ERROR Set(uint16_t id, Encoding::Buffer & in)
{
    ReturnErrorOnFailure(EnsureInitialized());

    // Find() returns offset/size (and may point value.b into the page); it does not
    // copy into Argument's buffer, so a 1-byte stub is enough to construct it.
    uint8_t temp[1] = { 0 };
    Encoding::Version2::Argument found(temp, sizeof(temp));
    uint16_t total          = 0;
    bool found_existing     = false;
    size_t found_page_index = 0;

    for (size_t index = 0; index < kPageCount; ++index)
    {
        ReturnErrorOnFailure(LoadPage(index));
        found.Reset();
        CHIP_ERROR err = FindOnPage(id, found, total);
        if (CHIP_NO_ERROR == err)
        {
            found_existing   = true;
            found_page_index = index;
            break;
        }
        if (CHIP_ERROR_NOT_FOUND != err)
        {
            if (index == 0)
            {
                return err;
            }
            // Secondary pages may contain unformatted leftover flash data; treat as empty.
            continue;
        }
    }

    if (found_existing)
    {
        // Only ActivateWrite() when the updated entry still fits on this page. Calling it
        // before a failed UpdateEntry() would leave sDirty set and cause LoadPage()/Commit()
        // to erase+rewrite an unmodified page (power-loss risk for unrelated credentials).
        const bool fits_on_page = (static_cast<size_t>(total - found.encoded_size) + in.Size()) <= kPageSize;
        if (fits_on_page)
        {
            uint8_t * page = sActivePage;
            ReturnErrorOnFailure(ActivateWrite(page));
            return UpdateEntry(page, in, total, found);
        }

        // Resize no longer fits on this page. Find another page with room before removing.
        bool has_dest          = false;
        bool dest_needs_format = false;
        size_t dest_page_index = 0;
        for (size_t index = 0; index < kPageCount; ++index)
        {
            if (index == found_page_index)
            {
                continue;
            }
            bool has_room       = false;
            bool needs_format   = false;
            uint16_t page_total = 0;
            ReturnErrorOnFailure(PageHasRoom(index, in.Size(), has_room, page_total, needs_format));
            if (has_room)
            {
                has_dest          = true;
                dest_needs_format = needs_format;
                dest_page_index   = index;
                break;
            }
        }
        VerifyOrReturnError(has_dest, CHIP_ERROR_INVALID_ARGUMENT);

        // Append to the destination page first so that loading the source page auto-commits
        // the new value to flash before the old entry is removed from the source page.
        // Commit the source page immediately after removal so a reset before the session
        // Commit() cannot leave duplicate copies across pages.
        ReturnErrorOnFailure(LoadPage(dest_page_index));
        uint8_t * page = sActivePage;
        ReturnErrorOnFailure(ActivateWrite(page));
        if (dest_needs_format)
        {
            memset(page, 0xff, kPageSize);
        }
        in.pOut = in.pBegin;
        ReturnErrorOnFailure(AppendEntry(page, in));
        ReturnErrorOnFailure(Commit());

        // since we have appended to a new page,
        // we need to remove the old entry from the old page
        ReturnErrorOnFailure(LoadPage(found_page_index));
        found.Reset();
        ReturnErrorOnFailure(FindOnPage(id, found, total));
        page = sActivePage;
        ReturnErrorOnFailure(ActivateWrite(page));
        ReturnErrorOnFailure(RemoveEntry(page, total, found));
        return Commit();
    }

    // Place as a new entry on the first page with room. Check capacity before ActivateWrite()
    // so full pages are never marked dirty (and later Commit()'d) without a real change.
    for (size_t index = 0; index < kPageCount; ++index)
    {
        bool has_room       = false;
        bool needs_format   = false;
        uint16_t page_total = 0;
        ReturnErrorOnFailure(PageHasRoom(index, in.Size(), has_room, page_total, needs_format));
        if (!has_room)
        {
            continue;
        }

        uint8_t * page = sActivePage;
        ReturnErrorOnFailure(ActivateWrite(page));
        if (needs_format)
        {
            memset(page, 0xff, kPageSize);
        }
        in.pOut = in.pBegin;
        return AppendEntry(page, in);
    }

    return CHIP_ERROR_INVALID_ARGUMENT;
}

// Core read path shared by all typed Get() overloads. Scans pages [0..kPageCount-1] via
// LoadPage() + DecodeTotal() + Version2::Find() until `id` is found or a decode error occurs.
// Maps CHIP_ERROR_NOT_FOUND to CHIP_DEVICE_ERROR_CONFIG_NOT_FOUND as expected by ProvisionStorage.
CHIP_ERROR Get(uint16_t id, Encoding::Version2::Argument & arg)
{
    ReturnErrorOnFailure(EnsureInitialized());

    CHIP_ERROR err = CHIP_ERROR_NOT_FOUND;
    for (size_t index = 0; index < kPageCount; ++index)
    {
        ReturnErrorOnFailure(LoadPage(index));
        uint16_t total = 0;
        Encoding::Buffer reader(sActivePage, kPageSize, true);
        err = DecodeTotal(reader, total);
        if (CHIP_NO_ERROR == err)
        {
            err = Encoding::Version2::Find(reader, id, arg);
        }
        if (CHIP_NO_ERROR == err)
        {
            break;
        }
        if (CHIP_ERROR_NOT_FOUND != err)
        {
            if (index == 0)
            {
                return err;
            }
            // Secondary pages may contain unformatted leftover flash data; treat as empty.
            err = CHIP_ERROR_NOT_FOUND;
        }
    }

    // ProvisionStorage expects CHIP_DEVICE_ERROR_CONFIG_NOT_FOUND
    VerifyOrReturnError(CHIP_ERROR_NOT_FOUND != err, CHIP_DEVICE_ERROR_CONFIG_NOT_FOUND);
    return err;
}

// Typed Set()/Get() wrappers: encode or decode Version2 arguments and delegate to the core
// Set(uint16_t, Encoding::Buffer &) and Get(uint16_t, Encoding::Version2::Argument &) functions.
// String overloads delegate to the binary overloads, adding NUL-termination on Get().

CHIP_ERROR Set(uint16_t id, uint8_t value)
{
    uint8_t temp[kArgumentBufferSize] = { 0 };
    Encoding::Version2::Argument arg(temp, sizeof(temp));
    ReturnErrorOnFailure(Encoding::Version2::Encode(id, &value, arg));
    return Set(id, arg);
}

CHIP_ERROR Get(uint16_t id, uint8_t & value)
{
    uint8_t temp[kArgumentBufferSize] = { 0 };
    Encoding::Version2::Argument arg(temp, sizeof(temp));
    ReturnErrorOnFailure(Get(id, arg));
    VerifyOrReturnError(Encoding::Version2::Type_Int8u == arg.type, CHIP_ERROR_INVALID_ARGUMENT);
    value = arg.value.u8;
    return CHIP_NO_ERROR;
}

CHIP_ERROR Set(uint16_t id, uint16_t value)
{
    uint8_t temp[kArgumentBufferSize] = { 0 };
    Encoding::Version2::Argument arg(temp, sizeof(temp));
    ReturnErrorOnFailure(Encoding::Version2::Encode(id, &value, arg));
    return Set(id, arg);
}

CHIP_ERROR Get(uint16_t id, uint16_t & value)
{
    uint8_t temp[kArgumentBufferSize] = { 0 };
    Encoding::Version2::Argument arg(temp, sizeof(temp));
    ReturnErrorOnFailure(Get(id, arg));
    VerifyOrReturnError(Encoding::Version2::Type_Int16u == arg.type, CHIP_ERROR_INVALID_ARGUMENT);
    value = arg.value.u16;
    return CHIP_NO_ERROR;
}

CHIP_ERROR Set(uint16_t id, uint32_t value)
{
    uint8_t temp[kArgumentBufferSize] = { 0 };
    Encoding::Version2::Argument arg(temp, sizeof(temp));
    ReturnErrorOnFailure(Encoding::Version2::Encode(id, &value, arg));
    return Set(id, arg);
}

CHIP_ERROR Get(uint16_t id, uint32_t & value)
{
    uint8_t temp[kArgumentBufferSize] = { 0 };
    Encoding::Version2::Argument arg(temp, sizeof(temp));
    ReturnErrorOnFailure(Get(id, arg));
    VerifyOrReturnError(Encoding::Version2::Type_Int32u == arg.type, CHIP_ERROR_INVALID_ARGUMENT);
    value = arg.value.u32;
    return CHIP_NO_ERROR;
}

CHIP_ERROR Set(uint16_t id, const uint8_t * value, size_t size)
{
    uint8_t temp[kArgumentBufferSize] = { 0 };
    Encoding::Version2::Argument arg(temp, sizeof(temp));
    ReturnErrorOnFailure(Encoding::Version2::Encode(id, value, size, arg));
    return Set(id, arg);
}

CHIP_ERROR Get(uint16_t id, uint8_t * value, size_t max_size, size_t & size)
{

    uint8_t temp[kArgumentBufferSize] = { 0 };
    Encoding::Version2::Argument arg(temp, sizeof(temp));
    ReturnErrorOnFailure(Get(id, arg));
    VerifyOrReturnError(Encoding::Version2::Type_Binary == arg.type, CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(arg.size <= max_size, CHIP_ERROR_BUFFER_TOO_SMALL);
    memcpy(value, arg.value.b, arg.size);
    size = arg.size;
    return CHIP_NO_ERROR;
}

CHIP_ERROR Set(uint16_t id, const char * value, size_t size)
{
    return Set(id, (const uint8_t *) value, size);
}

CHIP_ERROR Get(uint16_t id, char * value, size_t max_size, size_t & size)
{
    // No room for a NUL-terminated C string; reject before max_size - 1 (avoids underflow) and skip storage.
    VerifyOrReturnError(max_size > 0, CHIP_ERROR_INVALID_ARGUMENT);
    ReturnErrorOnFailure(Get(id, (uint8_t *) value, max_size - 1, size));
    // Binary Get does not NUL-terminate; DeviceInstanceInfoProvider requires it on success.
    value[size] = '\0';
    return CHIP_NO_ERROR;
}

// Initializes the flash storage backend and resets page-cache state.
// On Si917, loads page 0 from NWP common flash via EnsureInitialized(); on other platforms,
// anchors `sReadOnlyPage` at the end of the given flash region (`kStorageSize` bytes) and
// initializes the MSC peripheral.
CHIP_ERROR Initialize(uint32_t flash_addr, uint32_t flash_size)
{
#if SLI_SI91X_MCU_INTERFACE
    (void) flash_addr;
    (void) flash_size;
    Flash::sInitialized     = false;
    Flash::sActivePageIndex = 0;
    Flash::sDirty           = false;
    ReturnErrorOnFailure(Flash::EnsureInitialized());
#else // SLI_SI91X_MCU_INTERFACE
    if (flash_size > 0)
    {
        Flash::sReadOnlyPage = (uint8_t *) (flash_addr + flash_size - kStorageSize);
    }
    Flash::sActivePage      = Flash::sReadOnlyPage;
    Flash::sActivePageIndex = 0;
    Flash::sInitialized     = true;
    Flash::sDirty           = false;
    MSC_Init();
#endif
    return CHIP_NO_ERROR;
}

// Flushes `sTemporaryPage` to flash at PageAddress(sActivePageIndex) if the active page is
// dirty, erasing the sector before writing and clearing `sDirty`. Called explicitly at the
// end of a provisioning session and automatically by LoadPage() before switching away from
// a dirty page. The provisioning protocol calls it after every successful Write payload
// (ProvisionProtocolV2.cpp, WriteCommand::OnPayloadDecoded); callers that use Set() directly
// must call Commit() themselves, otherwise the update is lost on reset.
CHIP_ERROR Commit()
{
    if (Flash::sDirty && (Flash::sActivePage == Flash::sTemporaryPage))
    {
        uint8_t * page_addr = PageAddress(Flash::sActivePageIndex);
#if SLI_SI91X_MCU_INTERFACE
        // Erase the active page
        sl_status_t status =
            sl_si91x_command_to_write_common_flash((uint32_t) page_addr, Flash::sTemporaryPage, kPageSize, FLASH_ERASE);
        VerifyOrReturnError(status == SL_STATUS_OK, CHIP_ERROR_WRITE_FAILED);
        // Write to flash
        status = sl_si91x_command_to_write_common_flash((uint32_t) page_addr, Flash::sTemporaryPage, kPageSize, FLASH_WRITE);
        VerifyOrReturnError(status == SL_STATUS_OK, CHIP_ERROR_WRITE_FAILED);
#else
        // Erase page
        MSC_ErasePage((uint32_t *) page_addr);
        // Write to flash
        MSC_WriteWord((uint32_t *) page_addr, Flash::sTemporaryPage, kPageSize);
#endif // SLI_SI91X_MCU_INTERFACE
        Flash::sDirty = false;
    }
    return CHIP_NO_ERROR;
}

// Reports the size (in bytes) of a single flash page (`kPageSize`).
CHIP_ERROR GetFlashPageSize(uint32_t & size)
{
    size = kPageSize;
    return CHIP_NO_ERROR;
}

// Updates the base flash address (`sReadOnlyPage`) for multi-page credential storage.
// Flushes any dirty page to the previous base address via Commit() before switching regions,
// then invalidates the page cache (`sInitialized = false`, `sDirty = false`) so the next
// Set()/Get() reloads from the new address via EnsureInitialized() -> LoadPage().
// On Si917, enforces page alignment and ensures `kStorageSize` fits within NWP_FLASH_MAX_SIZE.
CHIP_ERROR SetCredentialsBaseAddress(uint32_t addr)
{
#if SLI_SI91X_MCU_INTERFACE
    VerifyOrReturnError((addr % kPageSize) == 0, CHIP_ERROR_INVALID_ARGUMENT);
    VerifyOrReturnError(addr <= (NWP_FLASH_MAX_SIZE - kStorageSize), CHIP_ERROR_INVALID_ARGUMENT);
#endif
    uint8_t * new_base = reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(addr));
    if (Flash::sReadOnlyPage == new_base)
    {
        return CHIP_NO_ERROR;
    }

    ReturnErrorOnFailure(Commit());

    Flash::sReadOnlyPage = new_base;
#if !(SLI_SI91X_MCU_INTERFACE)
    Flash::sActivePage = Flash::sReadOnlyPage;
#endif
    Flash::sActivePageIndex = 0;
    Flash::sInitialized     = false;
    Flash::sDirty           = false;
    return CHIP_NO_ERROR;
}

// Returns the current base flash address (`sReadOnlyPage`) configured for credential storage.
CHIP_ERROR GetCredentialsBaseAddress(uint32_t & addr)
{
    addr = (uint32_t) Flash::sReadOnlyPage;
    return CHIP_NO_ERROR;
}

// Computes the flash address of page `index` relative to `sReadOnlyPage`.
// Used by LoadPage() and Commit() to map a logical page index [0..kPageCount-1] to flash.
uint8_t * PageAddress(size_t index)
{
    return sReadOnlyPage + (index * kPageSize);
}

// Makes page `index` the active page (`sActivePage` / `sActivePageIndex`).
// If a different page is currently loaded and dirty, calls Commit() to flush it first.
// On Si917, reads the page from NWP common flash into `sTemporaryPage`; on other platforms,
// points `sActivePage` directly at mapped flash. Called by EnsureInitialized(), PageHasRoom(),
// Set(), and Get().
CHIP_ERROR LoadPage(size_t index)
{
    VerifyOrReturnError(index < kPageCount, CHIP_ERROR_INVALID_ARGUMENT);

    if (sInitialized && (index == sActivePageIndex))
    {
        return CHIP_NO_ERROR;
    }

    if (sDirty && (index != sActivePageIndex))
    {
        ReturnErrorOnFailure(Commit());
        // Commit() may have written to Flash,
        // reset sDirty otherwise the next LoadPage() will write to Flash again.
        // if reading into sTemporaryPage failed early.
        sDirty = false;
    }

#if SLI_SI91X_MCU_INTERFACE
    // Invalidate the cached page before reading into sTemporaryPage: a failed read may
    // partially overwrite sTemporaryPage, so a subsequent LoadPage(sActivePageIndex) must
    // not hit the early return and treat corrupted RAM as valid flash contents.
    sInitialized             = false;
    const uint32_t address   = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(PageAddress(index)));
    const sl_status_t status = sl_si91x_command_to_read_common_flash(address, kPageSize, sTemporaryPage);
    VerifyOrReturnError(status == SL_STATUS_OK, CHIP_ERROR_READ_FAILED);
    sActivePage = sTemporaryPage;
#else
    sActivePage = PageAddress(index);
#endif
    sActivePageIndex = index;
    sInitialized     = true;
    sDirty           = false;
    return CHIP_NO_ERROR;
}

// Deletes `found` from `page` by compacting trailing bytes left with memmove and updating
// the 2-byte page total header. Called by Set() when a resized entry must move to another page.
CHIP_ERROR RemoveEntry(uint8_t * page, uint16_t total, const Encoding::Version2::Argument & found)
{
    uint16_t temp_total = total - found.encoded_size;
    memmove(page + found.offset, page + found.offset + found.encoded_size, total - found.offset - found.encoded_size);
    Encoding::Buffer writer(page, kPageSize);
    return writer.Add(temp_total);
}

// Appends the encoded entry `in` at the end of `page` (using DecodeTotal() to find the end)
// and updates the 2-byte page total header. Returns CHIP_ERROR_INVALID_ARGUMENT if it does
// not fit. Called by Set() for new entries and for entries moved from another page.
CHIP_ERROR AppendEntry(uint8_t * page, Encoding::Buffer & in)
{
    uint16_t total = 0;
    Encoding::Buffer reader(page, kPageSize, true);
    ReturnErrorOnFailure(DecodeTotal(reader, total));

    VerifyOrReturnError(total + in.Size() <= kPageSize, CHIP_ERROR_INVALID_ARGUMENT);
    ReturnErrorOnFailure(in.Get(page + total, in.Size()));

    Encoding::Buffer writer(page, kPageSize);
    total = total + in.Size();
    return writer.Add(total);
}

// Updates an existing entry `found` on `page` with `in`. Overwrites in place if the encoded
// size is unchanged; otherwise compacts the remaining bytes and appends `in` at the end of
// `page`. Returns CHIP_ERROR_INVALID_ARGUMENT if the resized entry no longer fits on `page`
// (prompting Set() to relocate it via AppendEntry() + RemoveEntry()).
CHIP_ERROR UpdateEntry(uint8_t * page, Encoding::Buffer & in, uint16_t total, const Encoding::Version2::Argument & found)
{
    Encoding::Buffer writer(page, kPageSize);
    if (in.Size() == found.encoded_size)
    {
        // Same size, keep in place
        memset(page + found.offset, 0xff, found.encoded_size);
        return in.Get(page + found.offset, in.Size());
    }

    // Size change, move to the end of this page if it still fits
    uint16_t temp_total = total - found.encoded_size;
    VerifyOrReturnError(temp_total + in.Size() <= kPageSize, CHIP_ERROR_INVALID_ARGUMENT);
    memmove(page + found.offset, page + found.offset + found.encoded_size, total - found.offset - found.encoded_size);
    ReturnErrorOnFailure(in.Get(page + temp_total, in.Size()));
    total = temp_total + in.Size();
    return writer.Add(total);
}

// Searches the currently active page (`sActivePage`) for entry `id`, returning its metadata
// in `found` and the page's used-byte total in `total`. Helper used by Set().
CHIP_ERROR FindOnPage(uint16_t id, Encoding::Version2::Argument & found, uint16_t & total)
{
    Encoding::Buffer reader(sActivePage, kPageSize, true);
    ReturnErrorOnFailure(DecodeTotal(reader, total));
    return Encoding::Version2::Find(reader, id, found);
}

// Loads page `index` via LoadPage() and checks whether `needed` bytes can be appended to it.
// For secondary pages (`index > 0`), an unformatted/corrupted page is treated as empty with
// `needs_format = true` so callers clear it before appending. Used by Set().
CHIP_ERROR PageHasRoom(size_t index, size_t needed, bool & has_room, uint16_t & total, bool & needs_format)
{
    needs_format = false;
    ReturnErrorOnFailure(LoadPage(index));

    uint8_t temp[1] = { 0 };
    Encoding::Version2::Argument dummy(temp, sizeof(temp));
    // 0xFFFF is outside Protocol2::kIdMask (0x01ff), so Find() walks all entries and returns
    // CHIP_ERROR_NOT_FOUND iff both the header total and every entry on the page are valid.
    CHIP_ERROR err = FindOnPage(0xFFFF, dummy, total);
    if (CHIP_ERROR_NOT_FOUND != err)
    {
        if (index == 0)
        {
            return (CHIP_NO_ERROR == err) ? CHIP_ERROR_INTERNAL : err;
        }
        total        = sizeof(uint16_t);
        needs_format = true;
    }

    has_room = (total + needed) <= kPageSize;
    return CHIP_NO_ERROR;
}

} // namespace Flash
} // namespace Provision
} // namespace Silabs
} // namespace DeviceLayer
} // namespace chip
