// Copyright OSDS contributors. All Rights Reserved.

#pragma once

// The public half of the key that signs our setups (128 hex digits), written by scripts/sign-update.ps1 -NewKey.
// The private half stays in the Windows key store of the PC that makes the releases, never on GitHub.
// Empty: no setup counts as signed, and the menu only opens the release page. A changed key means that
// the versions players already have go back to that page, so they update by hand once.
inline constexpr char OsdsUpdateKeyHex[] = "6a03f7df9bae3b1b825e8307d5e31e03916df92d31a5bcf10aa3cfdaffc7dab6f287150b94b547a6446d56bf0fabca03a35326dfc905b02a4414ea852894a22c";
