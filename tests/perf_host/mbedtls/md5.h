#pragma once
// Host-only adapter for exercising the same Octo transaction code.
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/md5.h>
using mbedtls_md5_context=MD5_CTX;
inline void mbedtls_md5_init(MD5_CTX*){}
inline void mbedtls_md5_free(MD5_CTX*){}
inline int mbedtls_md5_starts_ret(MD5_CTX* c){return !MD5_Init(c);}
inline int mbedtls_md5_update_ret(MD5_CTX* c,const unsigned char* p,size_t n){return !MD5_Update(c,p,n);}
inline int mbedtls_md5_finish_ret(MD5_CTX* c,unsigned char* p){return !MD5_Final(p,c);}
