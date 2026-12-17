/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2020 AIC semiconductor.
 *
 * Data shared by the host and firmware IPC interfaces.
 */

#ifndef _IPC_SHARED_H_
#define _IPC_SHARED_H_

#include <linux/bits.h>

#include "lmac_mac.h"
#include "aicwf_config.h"

#define CO_BIT(pos) ((u32)BIT(pos))

#define NX_TXDESC_CNT0  8
#define NX_TXDESC_CNT1  64
#define NX_TXDESC_CNT2  64
#define NX_TXDESC_CNT3  32

/*
 * Number of Host buffers available for Data Rx handling (through DMA)
 */
#define IPC_RXBUF_CNT 128

/*
 * Number of shared descriptors available for Data RX handling
 */
#define IPC_RXDESC_CNT 128

/*
 * Number of Host buffers available for Radar events handling (through DMA)
 */
#define IPC_RADARBUF_CNT 16

/*
 * Number of Host buffers available for unsupported Rx vectors handling (through
 * DMA)
 */
#define IPC_UNSUPRXVECBUF_CNT 8

/*
 * Number of Host buffers available for Emb->App MSGs sending (through DMA)
 */
#define IPC_MSGE2A_BUF_CNT 64
/*
 * Number of Host buffers available for Debug Messages sending (through DMA)
 */
#define IPC_DBGBUF_CNT 32

/*
 * Length used in MSGs structures
 */
#define IPC_A2E_MSG_BUF_SIZE 127 /* size in 4-byte words */
#define IPC_E2A_MSG_SIZE_BASE 256 /* size in 4-byte words */

#define IPC_E2A_MSG_PARAM_SIZE IPC_E2A_MSG_SIZE_BASE

/*
 * Debug messages buffers size (in bytes)
 */
#define IPC_DBG_PARAM_SIZE 256

/*
 * Define used for Rx hostbuf validity.
 * This value should appear only when hostbuf was used for a Reception.
 */
#define RX_DMA_OVER_PATTERN 0xAAAAAA00

/*
 * Define used for MSG buffers validity.
 * This value will be written only when a MSG buffer is used for sending from
 * Emb to App.
 */
#define IPC_MSGE2A_VALID_PATTERN 0xADDEDE2A

/*
 * Define used for Debug messages buffers validity.
 * This value will be written only when a DBG buffer is used for sending from
 * Emb to App.
 */
#define IPC_DBG_VALID_PATTERN 0x000CACA0

/*
 *  Length of the receive vectors, in bytes
 */
#define DMA_HDR_PHYVECT_LEN 36

/*
 * Message struct/ID API version
 */
#define MSG_API_VER 33

/*
 * c.f LMAC/src/tx/tx_swdesc.h
 * Descriptor filled by the Host
 */
struct hostdesc {
	/* Size of the payload */
	u16 packet_len;
	u16 flags_ext;

	u32 hostid;
	/* Destination Address */
	struct mac_addr eth_dest_addr;
	/* Source Address */
	struct mac_addr eth_src_addr;
	/* Ethernet Type */
	__be16 ethertype;
	u8 ac;
	/* Packet TID (0xFF if not a QoS frame) */
	u8 tid;
	/* Interface Id */
	u8 vif_idx;
	/* Station Id (0xFF if station is unknown) */
	u8 staid;
	/* TX flags */
	u16 flags;
};

struct txdesc_api {
	/* Information provided by Host */
	struct hostdesc host;
};

struct txdesc_host {
	u32 ready;

	/* API of the embedded part */
	struct txdesc_api api;
};

/*
 * Comes from ipc_dma.h
 * Element in the pool of TX DMA bridge descriptors.
 */
struct dma_desc {
	/*
	 * Application subsystem address which is used as source address for DMA
	 * payload transfer
	 */
	u32 src;
	/*
	 * Points to the start of the embedded data buffer associated with this
	 * descriptor. This address acts as the destination address for the DMA
	 * payload transfer
	 */
	u32 dest;
	/* Complete length of the buffer in memory */
	u16 length;
	/* Control word for the DMA engine (e.g. for interrupt generation) */
	u16 ctrl;
	/* Pointer to the next element of the chained list */
	u32 next;
};

/* Type of errors */
enum {
	/* Recoverable error, not requiring any action from Upper MAC */
	DBG_ERROR_RECOVERABLE = 0,
	/*
	 * Fatal error, requiring Upper MAC to reset Lower MAC and HW and restart
	 * operation
	 */
	DBG_ERROR_FATAL
};

struct rxdesc_tag {
	/* Host Buffer Address */
	u32 host_id;
	/* Length */
	u32 frame_len;
	/* Status */
	u16 status;
};

/* Message structure for MSGs from Emb to App */
struct ipc_e2a_msg {
	u16 id; /* Message id. */
	u16 dummy_dest_id;
	u16 dummy_src_id;
	u16 param_len; /* Parameter embedded struct length. */
	u32 pattern; /* Used to stamp a valid MSG buffer */
	/* Parameter embedded struct. Must be word-aligned. */
	u32 param[IPC_E2A_MSG_PARAM_SIZE];
};

/* Message structure for Debug messages from Emb to App */
struct ipc_dbg_msg {
	u32 string[IPC_DBG_PARAM_SIZE / 4]; /* Debug string */
	u32 pattern; /* Used to stamp a valid buffer */
};

/*
 * Message structure for MSGs from App to Emb.
 * Actually a sub-structure will be used when filling the messages.
 */
struct ipc_a2e_msg {
	u32 dummy_word; /* used to cope with kernel message structure */
	u32 msg[IPC_A2E_MSG_BUF_SIZE]; /* body of the msg */
};

struct ipc_shared_rx_buf {
	/* Pointer to the host buffer client (IPC host client) structure. */
	u32 hostid;
	/* DMA address of the host buffer. */
	u32 dma_addr;
};

struct ipc_shared_rx_desc {
	/* DMA Address */
	u32 dma_addr;
};

/* Structure containing FW characteristics for compatibility checking */
struct compatibility_tag {
	/* Size of IPC shared memory */
	u16 ipc_shared_size;
	/* Message struct/ID API version */
	u16 msg_api;
	/* Version of IPC shared */
	u8 ipc_shared_version;
	/* Number of host buffers available for Emb->App MSGs sending */
	u8 msge2a_buf_cnt;
	/* Number of host buffers available for Debug Messages sending */
	u8 dbgbuf_cnt;
	/* Number of host buffers available for Radar events handling */
	u8 radarbuf_cnt;
	/* Number of host buffers available for unsupported Rx vectors handling */
	u8 unsuprxvecbuf_cnt;
	/* Number of shared descriptors available for Data RX handling */
	u8 rxdesc_cnt;
	/* Number of host buffers available for Data Rx handling */
	u8 rxbuf_cnt;
	/* Number of descriptors in BK TX queue (power of 2, min 4, max 64) */
	u8 bk_txq;
	/* Number of descriptors in BE TX queue (power of 2, min 4, max 64) */
	u8 be_txq;
	/* Number of descriptors in VI TX queue (power of 2, min 4, max 64) */
	u8 vi_txq;
	/* Number of descriptors in VO TX queue (power of 2, min 4, max 64) */
	u8 vo_txq;
	/* Number of descriptors in BCN TX queue (power of 2, min 4, max 64) */
	u8 bcn_txq;
};

/* Indexes are defined in the MIB shared structure */
struct ipc_shared_env_tag {
	struct compatibility_tag comp_info; /* FW characteristics */

	struct ipc_a2e_msg
		msg_a2e_buf; /* room for MSG to be sent from App to Emb */

	/* Fields for MSGs sending from Emb to App */
	struct ipc_e2a_msg
		msg_e2a_buf; /* room to build the MSG to be DMA Xferred */
	struct dma_desc
		msg_dma_desc; /* DMA descriptor for Emb->App MSGs Xfers */
	u32 msg_e2a_hostbuf_addr[IPC_MSGE2A_BUF_CNT]; /* buffers @ for DMA Xfers */

	/* Fields for Debug MSGs sending from Emb to App */
	struct ipc_dbg_msg
		dbg_buf; /* room to build the MSG to be DMA Xferred */
	struct dma_desc
		dbg_dma_desc; /* DMA descriptor for Emb->App MSGs Xfers */
	u32 dbg_hostbuf_addr[IPC_DBGBUF_CNT]; /* buffers @ for MSGs DMA Xfers */
	u32 la_dbginfo_addr; /* Host buffer address for the debug information */
	u32 pattern_addr;

	u32 radarbuf_hostbuf[IPC_RADARBUF_CNT]; /* buffers @ for Radar Events */
	/* Buffers for unsupported RX vectors. */
	u32 unsuprxvecbuf_hostbuf[IPC_UNSUPRXVECBUF_CNT];
	struct txdesc_host txdesc0[NX_USER_MAX][NX_TXDESC_CNT0];
	struct txdesc_host txdesc1[NX_USER_MAX][NX_TXDESC_CNT1];
	struct txdesc_host txdesc2[NX_USER_MAX][NX_TXDESC_CNT2];
	struct txdesc_host txdesc3[NX_USER_MAX][NX_TXDESC_CNT3];
	/* RX Descriptors Array */
	struct ipc_shared_rx_desc host_rxdesc[IPC_RXDESC_CNT];
	/* RX Buffers Array */
	struct ipc_shared_rx_buf host_rxbuf[IPC_RXBUF_CNT];

	u32 buffered[NX_REMOTE_STA_MAX][TID_MAX];

	u16 trace_pattern;
	u32 trace_start;
	u32 trace_end;
	u32 trace_size;
	u32 trace_offset;
	u32 trace_nb_compo;
	u32 trace_offset_compo;
};

extern struct ipc_shared_env_tag ipc_shared_env;

/*
 * IRQs from app to emb
 * Interrupts bits used for the TX descriptors of the AC queues
 * IPC TX descriptor interrupt mask
 */
#define IPC_IRQ_A2E_TXDESC 0xFF00

#define IPC_IRQ_A2E_TXDESC_FIRSTBIT (8)
#define IPC_IRQ_A2E_RXBUF_BACK      CO_BIT(5)
#define IPC_IRQ_A2E_RXDESC_BACK     CO_BIT(4)

#define IPC_IRQ_A2E_MSG CO_BIT(1)
#define IPC_IRQ_A2E_DBG CO_BIT(0)

#define IPC_IRQ_A2E_ALL (IPC_IRQ_A2E_TXDESC | IPC_IRQ_A2E_MSG | IPC_IRQ_A2E_DBG)

/* IRQs from emb to app */
#define IPC_IRQ_E2A_TXCFM_POS 7

#define IPC_IRQ_E2A_TXCFM (((1 << NX_TXQ_CNT) - 1) << IPC_IRQ_E2A_TXCFM_POS)

#define IPC_IRQ_E2A_UNSUP_RX_VEC CO_BIT(7)
#define IPC_IRQ_E2A_RADAR        CO_BIT(6)
#define IPC_IRQ_E2A_TBTT_SEC     CO_BIT(5)
#define IPC_IRQ_E2A_TBTT_PRIM    CO_BIT(4)
#define IPC_IRQ_E2A_RXDESC       CO_BIT(3)
#define IPC_IRQ_E2A_MSG_ACK      CO_BIT(2)
#define IPC_IRQ_E2A_MSG          CO_BIT(1)
#define IPC_IRQ_E2A_DBG          CO_BIT(0)

#define IPC_IRQ_E2A_ALL                                                        \
	(IPC_IRQ_E2A_TXCFM | IPC_IRQ_E2A_RXDESC | IPC_IRQ_E2A_MSG_ACK |            \
	 IPC_IRQ_E2A_MSG | IPC_IRQ_E2A_DBG | IPC_IRQ_E2A_TBTT_PRIM |               \
	 IPC_IRQ_E2A_TBTT_SEC | IPC_IRQ_E2A_RADAR | IPC_IRQ_E2A_UNSUP_RX_VEC)

/* FLAGS for RX desc */
#define IPC_RX_FORWARD  CO_BIT(1)
#define IPC_RX_INTRABSS CO_BIT(0)

/* IPC message TYPE */
enum {
	IPC_MSG_NONE = 0,
	IPC_MSG_WRAP,
	IPC_MSG_KMSG,

	IPC_DBG_STRING,

};

#endif /* _IPC_SHARED_H_ */
