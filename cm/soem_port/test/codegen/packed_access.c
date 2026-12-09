/*
 * packed_access.c -- code-generation probe for SOEM's OSAL_PACKED types
 * with the TI Arm compiler (armcl). Not linked into any image.
 *
 * Every function accesses packed members through a pointer whose
 * alignment the compiler cannot know (as SOEM does with frame and mailbox
 * buffers). On Cortex-M4 single LDR/LDRH/STR/STRH tolerate unaligned
 * addresses (CCR.UNALIGN_TRP = 0, nothing in C2000Ware sets it), but
 * LDRD/STRD/LDM/STM do not. tools/check_packed_codegen.py compiles this file
 * with the exact flags of the real build and fails if any of these
 * functions uses a multi-word access that is not SP-relative.
 */
#include "soem/soem.h"

uint32 cg_fmmu_logstart(const ec_fmmut *p) { return p->LogStart; }
void cg_fmmu_write(ec_fmmut *p, uint32 v)
{
   p->LogStart = v;
   p->LogLength = (uint16)v;
   p->PhysStart = (uint16)(v >> 16);
   p->FMMUactive = 1;
}
void cg_fmmu_copy(ec_fmmut *d, const ec_fmmut *s) { *d = *s; }
void cg_sm_copy(ec_smt *d, const ec_smt *s) { *d = *s; }
uint32 cg_sm_flags(const ec_smt *p) { return p->SMflags; }
uint16 cg_comt_ado(const ec_comt *p) { return p->ADO; }
void cg_comt_fill(ec_comt *p, uint16 adp, uint16 ado, uint16 len)
{
   p->ADP = adp;
   p->ADO = ado;
   p->dlength = len;
   p->irpt = 0;
}
void cg_comt_copy(ec_comt *d, const ec_comt *s) { *d = *s; }
uint32 cg_pdodesc(const ec_PDOdesct *p, int i) { return p->PDO[i]; }  /* offset 2 + 4i */
uint16 cg_pdoassign(const ec_PDOassignt *p, int i) { return p->index[i]; }
uint64 cg_soe_lword(const ec_SoElistt *p) { return p->lword[0]; }
void cg_soe_lword_wr(ec_SoElistt *p, uint64 v) { p->lword[0] = v; }
uint32 cg_soe_dword(const ec_SoElistt *p, int i) { return p->dword[i]; }
void cg_mbxheader_copy(ec_mbxheadert *d, const ec_mbxheadert *s) { *d = *s; }
uint16 cg_etherheader_etype(const ec_etherheadert *p) { return p->etype; }
void cg_alstatus_copy(ec_alstatust *d, const ec_alstatust *s) { *d = *s; }
