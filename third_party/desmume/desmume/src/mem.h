/*
	Copyright (C) 2005 Theo Berkau
	Copyright (C) 2005-2006 Guillaume Duhamel
	Copyright (C) 2008-2022 DeSmuME team

	This file is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 2 of the License, or
	(at your option) any later version.

	This file is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with the this software.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef MEM_H
#define MEM_H

#include <stdlib.h>
#include <assert.h>
#include <stdint.h>
#include "types.h"

//this was originally declared in MMU.h but we suffered some organizational problems and had to remove it
enum MMU_ACCESS_TYPE
{
	MMU_AT_CODE, //used for cpu prefetches
	MMU_AT_DATA, //used for cpu read/write
	MMU_AT_GPU,  //used for gpu read/write
	MMU_AT_DMA,  //used for dma read/write (blocks access to TCM)
	MMU_AT_DEBUG //used for emulator debugging functions (bypasses some debug handling)
};

static INLINE u8 T1ReadByte(u8* const mem, const u32 addr)
{
   return mem[addr];
}

static INLINE u16 pspnds_load_u16(const void *p)
{
	const u8 *b = (const u8 *)p;
#ifdef PSP
	if ((((uintptr_t)b) & 1u) == 0)
		return *(const u16 *)b;
	return (u16)(b[0] | (b[1] << 8));
#else
	return *(const u16 *)b;
#endif
}

static INLINE u32 pspnds_load_u32(const void *p)
{
	const u8 *b = (const u8 *)p;
#ifdef PSP
	if ((((uintptr_t)b) & 3u) == 0)
		return *(const u32 *)b;
	return (u32)b[0] | ((u32)b[1] << 8) | ((u32)b[2] << 16) | ((u32)b[3] << 24);
#else
	return *(const u32 *)b;
#endif
}

static INLINE void pspnds_store_u16(void *p, u16 val)
{
	u8 *b = (u8 *)p;
#ifdef PSP
	if ((((uintptr_t)b) & 1u) == 0) {
		*(u16 *)b = val;
		return;
	}
	b[0] = (u8)val;
	b[1] = (u8)(val >> 8);
#else
	*(u16 *)b = val;
#endif
}

static INLINE void pspnds_store_u32(void *p, u32 val)
{
	u8 *b = (u8 *)p;
#ifdef PSP
	if ((((uintptr_t)b) & 3u) == 0) {
		*(u32 *)b = val;
		return;
	}
	b[0] = (u8)val;
	b[1] = (u8)(val >> 8);
	b[2] = (u8)(val >> 16);
	b[3] = (u8)(val >> 24);
#else
	*(u32 *)b = val;
#endif
}

static INLINE u16 T1ReadWord_guaranteedAligned(void* const mem, const u32 addr)
{
	assert((addr&1)==0);
#ifdef MSB_FIRST
   return (((u8*)mem)[addr + 1] << 8) | ((u8*)mem)[addr];
#else
   return pspnds_load_u16((u8*)mem + addr);
#endif
}

static INLINE u16 T1ReadWord(void* const mem, const u32 addr)
{
#ifdef MSB_FIRST
   return (((u8*)mem)[addr + 1] << 8) | ((u8*)mem)[addr];
#else
   return pspnds_load_u16((u8*)mem + addr);
#endif
}

static INLINE u32 T1ReadLong_guaranteedAligned(u8* const  mem, const u32 addr)
{
	assert((addr&3)==0);
#ifdef MSB_FIRST
   return (mem[addr + 3] << 24 | mem[addr + 2] << 16 |
           mem[addr + 1] << 8 | mem[addr]);
#else
	return pspnds_load_u32(mem + addr);
#endif
}

static INLINE u32 T1ReadLong(u8* const  mem, u32 addr)
{
   addr &= ~3;
#ifdef MSB_FIRST
   return (mem[addr + 3] << 24 | mem[addr + 2] << 16 |
           mem[addr + 1] << 8 | mem[addr]);
#else
   return pspnds_load_u32(mem + addr);
#endif
}

static INLINE u64 T1ReadQuad(u8* const mem, const u32 addr)
{
#ifdef MSB_FIRST
   return (u64(mem[addr + 7]) << 56 | u64(mem[addr + 6]) << 48 |
           u64(mem[addr + 5]) << 40 | u64(mem[addr + 4]) << 32 |
           u64(mem[addr + 3]) << 24 | u64(mem[addr + 2]) << 16 |
           u64(mem[addr + 1]) << 8  | u64(mem[addr    ]));
#else
#ifdef PSP
	return (u64)pspnds_load_u32(mem + addr) | ((u64)pspnds_load_u32(mem + addr + 4) << 32);
#else
   return *((u64 *) (mem + addr));
#endif
#endif
}

static INLINE void T1WriteByte(u8* const mem, const u32 addr, const u8 val)
{
   mem[addr] = val;
}

static INLINE void T1WriteWord(u8* const mem, const u32 addr, const u16 val)
{
#ifdef MSB_FIRST
   mem[addr + 1] = val >> 8;
   mem[addr] = val & 0xFF;
#else
   pspnds_store_u16(mem + addr, val);
#endif
}

static INLINE void T1WriteLong(u8* const mem, const u32 addr, const u32 val)
{
#ifdef MSB_FIRST
   mem[addr + 3] = val >> 24;
   mem[addr + 2] = (val >> 16) & 0xFF;
   mem[addr + 1] = (val >> 8) & 0xFF;
   mem[addr] = val & 0xFF;
#else
   pspnds_store_u32(mem + addr, val);
#endif
}

static INLINE void T1WriteQuad(u8* const mem, const u32 addr, const u64 val)
{
#ifdef MSB_FIRST
	mem[addr + 7] = (val >> 56);
	mem[addr + 6] = (val >> 48) & 0xFF;
	mem[addr + 5] = (val >> 40) & 0xFF;
	mem[addr + 4] = (val >> 32) & 0xFF;
	mem[addr + 3] = (val >> 24) & 0xFF;
    mem[addr + 2] = (val >> 16) & 0xFF;
    mem[addr + 1] = (val >> 8) & 0xFF;
    mem[addr] = val & 0xFF;
#else
#ifdef PSP
	pspnds_store_u32(mem + addr, (u32)val);
	pspnds_store_u32(mem + addr + 4, (u32)(val >> 32));
#else
	*((u64 *) (mem + addr)) = val;
#endif
#endif
}

static INLINE u16 HostReadWord(u8* const mem, const u32 addr)
{
   return pspnds_load_u16(mem + addr);
}

static INLINE void HostWriteByte(u8* const mem, const u32 addr, const u8 val)
{
   mem[addr] = val;
}

static INLINE void HostWriteWord(u8* const mem, const u32 addr, const u16 val)
{
   pspnds_store_u16(mem + addr, val);
}

static INLINE void HostWriteLong(u8* const mem, const u32 addr, const u32 val)
{
   pspnds_store_u32(mem + addr, val);
}

static INLINE void HostWriteTwoWords(u8* const mem, const u32 addr, const u32 val)
{
#ifdef MSB_FIRST
   pspnds_store_u16(mem + addr + 2, (u16)(val >> 16));
   pspnds_store_u16(mem + addr, (u16)(val & 0xFFFF));
#else
   pspnds_store_u32(mem + addr, val);
#endif
}

#endif
