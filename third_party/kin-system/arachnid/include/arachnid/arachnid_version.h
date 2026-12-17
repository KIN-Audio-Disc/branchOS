/* arachnid_version.h — the single source of truth for arachnid's version.
 *
 * project(arachnid VERSION 0.1.0) in CMakeLists.txt is kept in sync by a test,
 * and docs/VERSIONING.md holds the bump rules. Keep this header freestanding:
 * it declares only macros, so a -nostdlib translation unit can include it
 * (same rule as morpho_version.h).
 */
#ifndef ARACHNID_VERSION_H
#define ARACHNID_VERSION_H

#define ARACHNID_VERSION_MAJOR 0
#define ARACHNID_VERSION_MINOR 1
#define ARACHNID_VERSION_PATCH 0

/* String form, for logs and debug records. A test asserts this string equals
 * the CMake project version and the three numbers above. */
#define ARACHNID_VERSION_STRING "0.1.0"

#endif /* ARACHNID_VERSION_H */
