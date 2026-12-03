# Patch step for openssl-cmake: download OpenSSL from the OpenSSL project's
# GitHub release instead of mirror.viaduck.org.
#
# Usage: cmake -DFILE=<openssl-cmake>/cmake/BuildOpenSSL.cmake -P OpenSSLFromGitHub.cmake
#
# Fails if the line to replace is missing, so that re-pinning openssl-cmake to
# a commit that changes it cannot silently fall back to the mirror, and if
# openssl-cmake no longer reads OPENSSL_BUILD_HASH, which would silently drop
# the tarball's hash check.

set(MIRROR_URL "URL https://mirror.viaduck.org/openssl/openssl-\${OPENSSL_BUILD_VERSION}.tar.gz")
set(GITHUB_URL "URL https://github.com/openssl/openssl/releases/download/openssl-\${OPENSSL_BUILD_VERSION}/openssl-\${OPENSSL_BUILD_VERSION}.tar.gz")

file(READ "${FILE}" CONTENT)
string(FIND "${CONTENT}" "URL_HASH SHA256=\${OPENSSL_BUILD_HASH}" HASH_USED)
if(HASH_USED EQUAL -1)
    message(FATAL_ERROR "OpenSSLFromGitHub.cmake: ${FILE} no longer applies OPENSSL_BUILD_HASH; the OpenSSL download would not be checked")
endif()
string(FIND "${CONTENT}" "${GITHUB_URL}" ALREADY_PATCHED)
if(NOT ALREADY_PATCHED EQUAL -1)
    return()
endif()
string(FIND "${CONTENT}" "${MIRROR_URL}" FOUND)
if(FOUND EQUAL -1)
    message(FATAL_ERROR "OpenSSLFromGitHub.cmake: \"${MIRROR_URL}\" not found in ${FILE}; update the patch for this openssl-cmake commit")
endif()
string(REPLACE "${MIRROR_URL}" "${GITHUB_URL}" CONTENT "${CONTENT}")
file(WRITE "${FILE}" "${CONTENT}")
