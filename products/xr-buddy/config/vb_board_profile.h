/* vb_board_profile.h — selects the board profile header at compile time.
 *
 * The build passes exactly one of -DVB_BOARD_DBG / -DVB_BOARD_PROD /
 * -DVB_BOARD_EVB (firmware/gcc/Makefile VB_BOARD=dbg|prod|evb). Code that needs
 * profile facts includes this header, never a concrete board_*.h.
 */
#ifndef VB_XR872_BOARD_PROFILE_H
#define VB_XR872_BOARD_PROFILE_H

#if defined(VB_BOARD_DBG)
#include "board_dbg.h"
#elif defined(VB_BOARD_PROD)
#include "board_prod.h"
#elif defined(VB_BOARD_EVB)
#include "board_evb.h"
#else
#error "VB_BOARD profile not selected: define VB_BOARD_DBG, VB_BOARD_PROD or VB_BOARD_EVB"
#endif

#endif /* VB_XR872_BOARD_PROFILE_H */
