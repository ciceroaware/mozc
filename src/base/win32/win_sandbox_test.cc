// Copyright 2010-2021, Google Inc.
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
//
//     * Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//     * Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
//     * Neither the name of Google Inc. nor the names of its
// contributors may be used to endorse or promote products derived from
// this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

#include "base/win32/win_sandbox.h"

#include <aclapi.h>
#include <sddl.h>
#include <wil/resource.h>
#include <windows.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "absl/types/span.h"
#include "base/file/temp_dir.h"
#include "base/win32/wide_char.h"
#include "testing/gunit.h"
#include "testing/mozctest.h"

namespace mozc {
namespace {

class TestableWinSandbox : public WinSandbox {
 public:
  TestableWinSandbox() = delete;
  TestableWinSandbox(const TestableWinSandbox&) = delete;
  TestableWinSandbox& operator=(const TestableWinSandbox&) = delete;

  // Change access rights.
  using WinSandbox::GetSDDL;
};

void VerifySidContained(absl::Span<const Sid> sids,
                        WELL_KNOWN_SID_TYPE expected_well_known_sid) {
  Sid expected_sid(expected_well_known_sid);
  for (size_t i = 0; i < sids.size(); ++i) {
    Sid temp_sid = sids[i];
    if (::EqualSid(expected_sid.GetPSID(), temp_sid.GetPSID())) {
      // Found!
      return;
    }
  }
  ADD_FAILURE() << "Not found. Expected SID: " << expected_well_known_sid;
}

struct AllApplicationPackagesAces {
  // The number of all the ACEs in the DACL.
  DWORD total_ace_count = 0;
  // The number of access-allowed ACEs for "ALL APPLICATION PACKAGES".
  DWORD ace_count = 0;
  // The union of access masks of such ACEs.
  ACCESS_MASK mask = 0;
};

AllApplicationPackagesAces GetAllApplicationPackagesAces(
    const std::wstring& file_name) {
  AllApplicationPackagesAces result;
  PACL dacl = nullptr;
  wil::unique_hlocal_security_descriptor security_descriptor;
  const DWORD error = ::GetNamedSecurityInfoW(
      file_name.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
      nullptr, &dacl, nullptr, security_descriptor.put());
  EXPECT_EQ(error, ERROR_SUCCESS);
  if (error != ERROR_SUCCESS || dacl == nullptr) {
    return result;
  }
  EXPECT_TRUE(::IsValidAcl(dacl));
  const Sid all_application_packages(WinBuiltinAnyPackageSid);
  result.total_ace_count = dacl->AceCount;
  for (DWORD i = 0; i < dacl->AceCount; ++i) {
    void* ace = nullptr;
    if (!::GetAce(dacl, i, &ace)) {
      ADD_FAILURE() << "GetAce failed. index: " << i;
      continue;
    }
    if (static_cast<const ACE_HEADER*>(ace)->AceType !=
        ACCESS_ALLOWED_ACE_TYPE) {
      continue;
    }
    auto* allowed_ace = static_cast<ACCESS_ALLOWED_ACE*>(ace);
    if (!::EqualSid(&allowed_ace->SidStart,
                    const_cast<SID*>(all_application_packages.GetPSID()))) {
      continue;
    }
    ++result.ace_count;
    result.mask |= allowed_ace->Mask;
  }
  return result;
}

TEST(WinSandboxTest, GetSidsToDisable) {
  wil::unique_process_handle process_token;
  ::OpenProcessToken(::GetCurrentProcess(), TOKEN_ALL_ACCESS,
                     process_token.put());

  const std::vector<Sid> lockdown = WinSandbox::GetSidsToDisable(
      process_token.get(), WinSandbox::USER_LOCKDOWN);
  const std::vector<Sid> restricted = WinSandbox::GetSidsToDisable(
      process_token.get(), WinSandbox::USER_RESTRICTED);
  const std::vector<Sid> limited = WinSandbox::GetSidsToDisable(
      process_token.get(), WinSandbox::USER_LIMITED);
  const std::vector<Sid> interactive = WinSandbox::GetSidsToDisable(
      process_token.get(), WinSandbox::USER_INTERACTIVE);
  const std::vector<Sid> non_admin = WinSandbox::GetSidsToDisable(
      process_token.get(), WinSandbox::USER_NON_ADMIN);
  const std::vector<Sid> restricted_same_access = WinSandbox::GetSidsToDisable(
      process_token.get(), WinSandbox::USER_RESTRICTED_SAME_ACCESS);
  const std::vector<Sid> unprotect = WinSandbox::GetSidsToDisable(
      process_token.get(), WinSandbox::USER_UNPROTECTED);

  EXPECT_TRUE(restricted.size() == lockdown.size());
  VerifySidContained(lockdown, WinBuiltinUsersSid);

  VerifySidContained(limited, WinAuthenticatedUserSid);

  EXPECT_TRUE(non_admin.size() == interactive.size());

  EXPECT_EQ(restricted_same_access.size(), 0);

  EXPECT_EQ(unprotect.size(), 0);
}

TEST(WinSandboxTest, GetPrivilegesToDisable) {
  wil::unique_process_handle process_token;
  ::OpenProcessToken(::GetCurrentProcess(), TOKEN_ALL_ACCESS,
                     process_token.put());

  WinSandbox::GetPrivilegesToDisable(process_token.get(),
                                     WinSandbox::USER_LOCKDOWN);
  WinSandbox::GetPrivilegesToDisable(process_token.get(),
                                     WinSandbox::USER_RESTRICTED);
  WinSandbox::GetPrivilegesToDisable(process_token.get(),
                                     WinSandbox::USER_LIMITED);
  WinSandbox::GetPrivilegesToDisable(process_token.get(),
                                     WinSandbox::USER_INTERACTIVE);
  WinSandbox::GetPrivilegesToDisable(process_token.get(),
                                     WinSandbox::USER_NON_ADMIN);
  const std::vector<LUID> restricted_same_access =
      WinSandbox::GetPrivilegesToDisable(
          process_token.get(), WinSandbox::USER_RESTRICTED_SAME_ACCESS);
  const std::vector<LUID> unprotect = WinSandbox::GetPrivilegesToDisable(
      process_token.get(), WinSandbox::USER_UNPROTECTED);

  EXPECT_EQ(restricted_same_access.size(), 0);
  EXPECT_EQ(unprotect.size(), 0);
}

TEST(WinSandboxTest, GetSidsToRestrict) {
  wil::unique_process_handle process_token;
  ::OpenProcessToken(::GetCurrentProcess(), TOKEN_ALL_ACCESS,
                     process_token.put());

  const std::vector<Sid> lockdown = WinSandbox::GetSidsToRestrict(
      process_token.get(), WinSandbox::USER_LOCKDOWN);
  WinSandbox::GetSidsToRestrict(process_token.get(),
                                WinSandbox::USER_RESTRICTED);
  const std::vector<Sid> limited = WinSandbox::GetSidsToRestrict(
      process_token.get(), WinSandbox::USER_LIMITED);
  const std::vector<Sid> interactive = WinSandbox::GetSidsToRestrict(
      process_token.get(), WinSandbox::USER_INTERACTIVE);
  WinSandbox::GetSidsToRestrict(process_token.get(),
                                WinSandbox::USER_NON_ADMIN);
  WinSandbox::GetSidsToRestrict(process_token.get(),
                                WinSandbox::USER_RESTRICTED_SAME_ACCESS);
  WinSandbox::GetSidsToRestrict(process_token.get(),
                                WinSandbox::USER_UNPROTECTED);

  EXPECT_EQ(lockdown.size(), 1);
  VerifySidContained(lockdown, WinNullSid);

  VerifySidContained(limited, WinBuiltinUsersSid);

  VerifySidContained(interactive, WinBuiltinUsersSid);
}

constexpr wchar_t kDummyUserSID[] = L"S-8";
constexpr wchar_t kDummyGroupSID[] = L"S-9";

std::wstring GetSDDL(WinSandbox::ObjectSecurityType type) {
  return TestableWinSandbox::GetSDDL(type, kDummyUserSID, kDummyGroupSID);
}

TEST(WinSandboxTest, GetSDDLForSharablePipe) {
  EXPECT_EQ(GetSDDL(WinSandbox::kSharablePipe),
            L"O:S-8"
            L"G:S-9"
            L"D:(A;;;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x0012019B;;;AC)"
            L"(A;;GA;;;S-8)"
            L"S:(ML;;NX;;;LW)");
}

TEST(WinSandboxTest, GetSDDLForLooseSharablePipe) {
  EXPECT_EQ(GetSDDL(WinSandbox::kLooseSharablePipe),
            L"O:S-8"
            L"G:S-9"
            L"D:(A;;;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x0012019B;;;AC)"
            L"(A;;GA;;;S-8)(A;;0x0012019B;;;RC)"
            L"S:(ML;;NX;;;LW)");
}

TEST(WinSandboxTest, GetSDDLForSharableEvent) {
  EXPECT_EQ(GetSDDL(WinSandbox::kSharableEvent),
            L"O:S-8"
            L"G:S-9"
            L"D:(A;;;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)(A;;GX;;;AC)(A;;GA;;;S-8)"
            L"(A;;GX;;;RC)"
            L"S:(ML;;NX;;;LW)");
}

TEST(WinSandboxTest, GetSDDLForSharableMutex) {
  EXPECT_EQ(GetSDDL(WinSandbox::kSharableMutex),
            L"O:S-8"
            L"G:S-9"
            L"D:(A;;;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)(A;;GX;;;AC)(A;;GA;;;S-8)"
            L"(A;;GX;;;RC)"
            L"S:(ML;;NX;;;LW)");
}

TEST(WinSandboxTest, GetSDDLForSharableFileForRead) {
  EXPECT_EQ(GetSDDL(WinSandbox::kSharableFileForRead),
            L"O:S-8"
            L"G:S-9"
            L"D:(A;;;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)(A;;GR;;;AC)(A;;GA;;;S-8)"
            L"(A;;GR;;;RC)"
            L"S:(ML;;NWNX;;;LW)");
}

TEST(WinSandboxTest, GetSDDLForIPCServerProcess) {
  EXPECT_EQ(GetSDDL(WinSandbox::kIPCServerProcess),
            L"O:S-8"
            L"G:S-9"
            L"D:(A;;;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x1000;;;AC)(A;;GA;;;S-8)"
            L"(A;;0x1000;;;RC)");
}

TEST(WinSandboxTest, GetSDDLForPrivateObject) {
  EXPECT_EQ(GetSDDL(WinSandbox::kPrivateObject),
            L"O:S-8"
            L"G:S-9"
            L"D:(A;;;;;OW)(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;S-8)");
}

TEST(WinSandboxTest, EnsureAllApplicationPackagesPermisssion) {
  constexpr ACCESS_MASK kBaseMask =
      FILE_READ_DATA | FILE_READ_EA | READ_CONTROL | SYNCHRONIZE;
  constexpr ACCESS_MASK kProgramFilesMask = FILE_EXECUTE | kBaseMask;
  constexpr ACCESS_MASK kConfigFileMask =
      FILE_GENERIC_READ | FILE_READ_ATTRIBUTES | kBaseMask;

  const TempFile temp_file = testing::MakeTempFileOrDie();
  const std::wstring file_name = win32::Utf8ToWide(temp_file.path());

  const AllApplicationPackagesAces initial =
      GetAllApplicationPackagesAces(file_name);
  ASSERT_GT(initial.total_ace_count, 0);
  // This test assumes that files in the temporary directory are not visible
  // from AppContainer by default.
  ASSERT_EQ(initial.ace_count, 0);

  // An ACE should be added while keeping existing ACEs.
  EXPECT_TRUE(WinSandbox::EnsureAllApplicationPackagesPermisssion(
      file_name, WinSandbox::AppContainerVisibilityType::kProgramFiles));
  const AllApplicationPackagesAces first =
      GetAllApplicationPackagesAces(file_name);
  EXPECT_EQ(first.total_ace_count, initial.total_ace_count + 1);
  EXPECT_EQ(first.ace_count, 1);
  EXPECT_EQ(first.mask, kProgramFilesMask);

  // Nothing should happen when the desired ACE already exists.
  EXPECT_TRUE(WinSandbox::EnsureAllApplicationPackagesPermisssion(
      file_name, WinSandbox::AppContainerVisibilityType::kProgramFiles));
  const AllApplicationPackagesAces second =
      GetAllApplicationPackagesAces(file_name);
  EXPECT_EQ(second.total_ace_count, first.total_ace_count);
  EXPECT_EQ(second.ace_count, 1);
  EXPECT_EQ(second.mask, kProgramFilesMask);

  // Missing access rights should be added.
  EXPECT_TRUE(WinSandbox::EnsureAllApplicationPackagesPermisssion(
      file_name, WinSandbox::AppContainerVisibilityType::kConfigFile));
  const AllApplicationPackagesAces third =
      GetAllApplicationPackagesAces(file_name);
  EXPECT_EQ(third.mask & kConfigFileMask, kConfigFileMask);
  EXPECT_EQ(third.mask & kProgramFilesMask, kProgramFilesMask);
}

TEST(WinSandboxTest, EnsureAllApplicationPackagesPermisssionForMissingFile) {
  const TempDirectory temp_dir = testing::MakeTempDirectoryOrDie();
  const std::wstring file_name =
      win32::Utf8ToWide(temp_dir.path()) + L"\\does_not_exist";
  EXPECT_FALSE(WinSandbox::EnsureAllApplicationPackagesPermisssion(
      file_name, WinSandbox::AppContainerVisibilityType::kConfigFile));
}

constexpr SECURITY_INFORMATION kDaclAndLabel =
    DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION;

std::wstring ToSddl(PSECURITY_DESCRIPTOR descriptor) {
  wil::unique_hlocal_string sddl;
  if (!::ConvertSecurityDescriptorToStringSecurityDescriptorW(
          descriptor, SDDL_REVISION_1, kDaclAndLabel, sddl.put(), nullptr)) {
    return L"";
  }
  return sddl.get();
}

// Returns the DACL and the integrity label of |path| in SDDL.
std::wstring GetSddl(const std::wstring& path) {
  wil::unique_hlocal_security_descriptor descriptor;
  if (::GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, kDaclAndLabel,
                              nullptr, nullptr, nullptr, nullptr,
                              descriptor.put()) != ERROR_SUCCESS) {
    return L"";
  }
  return ToSddl(descriptor.get());
}

// Returns |sddl| in the form that GetSddl returns for the same content.
std::wstring NormalizeSddl(const std::wstring& sddl) {
  wil::unique_hlocal_security_descriptor descriptor;
  if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
          sddl.c_str(), SDDL_REVISION_1, descriptor.put(), nullptr)) {
    return L"";
  }
  return ToSddl(descriptor.get());
}

// Replaces the DACL of |path| with |sddl| without inheriting from the parent.
bool SetProtectedDacl(const std::wstring& path, const std::wstring& sddl) {
  wil::unique_hlocal_security_descriptor descriptor;
  if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
          sddl.c_str(), SDDL_REVISION_1, descriptor.put(), nullptr)) {
    return false;
  }
  BOOL present = FALSE;
  BOOL defaulted = FALSE;
  PACL dacl = nullptr;
  if (!::GetSecurityDescriptorDacl(descriptor.get(), &present, &dacl,
                                   &defaulted)) {
    return false;
  }
  return ::SetNamedSecurityInfoW(
             const_cast<wchar_t*>(path.c_str()), SE_FILE_OBJECT,
             DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
             nullptr, nullptr, dacl, nullptr) == ERROR_SUCCESS;
}

std::wstring GetCurrentUserSid() {
  wil::unique_process_handle token;
  BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
  DWORD size = 0;
  wil::unique_hlocal_string sid;
  if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, token.put()) ||
      !::GetTokenInformation(token.get(), TokenUser, buffer, sizeof(buffer),
                             &size) ||
      !::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid,
                                sid.put())) {
    return L"";
  }
  return sid.get();
}

TEST(WinSandboxTest, EnsureDirectoryWritableFromSandbox) {
  const std::wstring user_sid = GetCurrentUserSid();
  ASSERT_FALSE(user_sid.empty());
  const TempDirectory temp_dir = testing::MakeTempDirectoryOrDie();
  const std::wstring dir = win32::Utf8ToWide(temp_dir.path());
  const std::wstring child = dir + L"\\child.txt";
  {
    wil::unique_hfile file(::CreateFileW(child.c_str(), GENERIC_WRITE, 0,
                                         nullptr, CREATE_NEW, 0, nullptr));
    ASSERT_TRUE(file);
  }

  // The user is not listed, and there is no integrity label.
  const std::wstring others = L"(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)";
  // Makes sure that |temp_dir| can be deleted.
  const auto restore = wil::scope_exit(
      [&] { SetProtectedDacl(dir, L"D:(A;OICI;FA;;;" + user_sid + L")"); });
  ASSERT_TRUE(SetProtectedDacl(dir, L"D:" + others));
  ASSERT_EQ(GetSddl(dir), NormalizeSddl(L"D:PAI" + others));

  EXPECT_TRUE(WinSandbox::EnsureDirectoryWritableFromSandbox(dir));
  const std::wstring expected =
      NormalizeSddl(L"D:PAI(A;OICI;FA;;;" + user_sid + L")" + others +
                    L"S:AI(ML;OICI;NW;;;LW)");
  EXPECT_EQ(GetSddl(dir), expected);
  // The existing file inherits both.
  EXPECT_EQ(GetSddl(child), NormalizeSddl(L"D:AI(A;ID;FA;;;" + user_sid +
                                          L")(A;ID;FA;;;BA)(A;ID;FA;;;SY)"
                                          L"S:AI(ML;ID;NW;;;LW)"));

  // There is nothing to update for the second time.
  EXPECT_TRUE(WinSandbox::EnsureDirectoryWritableFromSandbox(dir));
  EXPECT_EQ(GetSddl(dir), expected);
}

TEST(WinSandboxTest, EnsureDirectoryWritableFromSandboxKeepsDacl) {
  const std::wstring user_sid = GetCurrentUserSid();
  ASSERT_FALSE(user_sid.empty());
  const TempDirectory temp_dir = testing::MakeTempDirectoryOrDie();
  const std::wstring dir = win32::Utf8ToWide(temp_dir.path());

  // The user is already listed, and there is no integrity label.
  const std::wstring dacl =
      L"D:PAI(A;OICI;FA;;;SY)(A;OICI;FA;;;" + user_sid + L")";
  ASSERT_TRUE(SetProtectedDacl(dir, dacl));
  ASSERT_EQ(GetSddl(dir), NormalizeSddl(dacl));

  EXPECT_TRUE(WinSandbox::EnsureDirectoryWritableFromSandbox(dir));
  EXPECT_EQ(GetSddl(dir), NormalizeSddl(dacl + L"S:AI(ML;OICI;NW;;;LW)"));
}

TEST(WinSandboxTest, EnsureDirectoryWritableFromSandboxNotFound) {
  const TempDirectory temp_dir = testing::MakeTempDirectoryOrDie();
  const std::wstring dir = win32::Utf8ToWide(temp_dir.path());
  EXPECT_FALSE(
      WinSandbox::EnsureDirectoryWritableFromSandbox(dir + L"\\not_found"));
}

}  // namespace
}  // namespace mozc
