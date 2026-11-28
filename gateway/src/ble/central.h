/*
 * Bluetooth central: finds XIAOs and sets up each connection.
 *
 * Scans for devices advertising the Memfault Diagnostic Service, keeps up
 * to CONFIG_GATEWAY_MAX_XIAOS connected, and takes each new connection
 * through (see enum link_step in link.h):
 *
 *   pair → ATT MTU exchange → discover MDS → read serial and project key
 *   → look up (or create) the XIAO's registry record → discover the fetal heart rate service and SMP
 *   → subscribe, one at a time (fetal heart rate, SMP responses, MDS chunks) → ready
 *
 * With CONFIG_GATEWAY_SECURE_PAIRING the order is instead: ATT MTU
 * exchange → (in the discovery queue) certificate handshake and level 4
 * OOB pairing (secure_pairing.h) → discover MDS → the serial must match the
 * certificate → as above.
 *
 * Discovery uses NCS's GATT Discovery Manager, which handles one
 * discovery at a time, so links wait their turn.
 */
#pragma once

int central_start(void);
