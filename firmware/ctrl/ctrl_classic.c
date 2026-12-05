/*
 * ctrl_classic.c: classic Bluetooth (basic rate) on our own controller
 * without a host (plan 20 M5.1, analysis/bt/ctrl/m5-plan.md section 3).
 * Clean room: written from m5-classic-trace.md (what BBLib2 wrote and read
 * in the emulator while a scripted phone paged it and held the link,
 * sections 3, 4, 8 to 14, the unit's corrections of section 39 and the
 * piconet clock event of section 40), m5-ring.md (the ring entries),
 * registers.md, the M0 notes and the Bluetooth Core Specification (Vol 2:
 * Part B 6.3.3.1 the sync word, 6.5 the packets; Part C the link manager),
 * never from the vendor code. One link, as slave, on air slot (piconet) P =
 * 1 and data slot k = 1 (with a host 3, see the end of this comment), as
 * BBLib2's; the EIR of an inquiry response from data slot 2. Both own
 * builds: CTRL=own as below, CTRL=own HOST=1 with the host's side.
 *
 *   address  a classic test BD_ADDR made at every OWN START (48 random bits,
 *            the LAP outside 0x9E8B00..0x9E8B3F, never the unit's own
 *            addresses): the phone has a bond with device 1's public address
 *            and must never page into this build
 *   prep     once per session at the first CLASSIC (the classic rows the M2
 *            bring up leaves out, m2-recipe.md): the AFH reset of piconet 1
 *            (B16), its command 0x60A0 and fine counter (C10), our sync word
 *            entry (C13) at 0x4F1280 from our LAP (the Core spec's BCH code,
 *            sync_word below), the class of device 0x240414 at 0x4F128C
 *            (B15), the general inquiry access code's entry at 0x4F1290 (C33),
 *            the scan mode word 0x4F0910 = 0, 4, 0x24 (C14's part)
 *   scans    m5-classic-trace.md 3.1 in the trace's order: data slot 1 set
 *            up (D1..D5); with disc the inquiry scan (0x4F08F4 = 0x10,
 *            0x4F0916/18 = 0x2400, clock entry 1, 0x4F0910 bit 0, data slot
 *            2 with the EIR "TimeBox-Own" handed over in its TX buffer 0,
 *            0x4F0122 bit 13); the page scan (clock entry 1 flags bit 0,
 *            0x4F0910 bits 2..3 = 1 for R1, 0x4F0122 bit 7, the command
 *            0x2000 | P << 11, 0x4F091A = 0x1000). Then the ring: the Core
 *            spec's default activities, page scan window 0x12 slots (9
 *            entries `6003 4001`: kind 3, piconet 1, data slot 1) every
 *            0x800 slots (1024 entries), inquiry scan window 0x12 slots (9
 *            entries `600A 4002`) every 0x1000 slots, half a page scan
 *            interval after the page scan's windows; before each inquiry
 *            window 0x4F091A = 0x1000 and 0x4F0122 bits 0, 1 (its response
 *            events: the handler clears both and counts one response)
 *   hit      0x4F0162 bit 7 (the master's FHS, page scan), in the handler,
 *            4.2 and 4.3 of the trace in one run: bits 7 and 13 of 0x4F0122
 *            cleared, RX flag B = 1, clock entry 1 flags 0; the FHS block
 *            read (the sync entry of air slot P, its class of device, the
 *            master's clock at 0x4F12C4, the flags and the clock offset); the
 *            LT_ADDR from flags bits 3..5 to clock entry 1 + 0x1C; the
 *            piconet clock event; the no receive counter of data slot 1 at 0
 *            with the limit 800; then the setup: clock entry 1 mode 1, the
 *            device state slot, both TX buffers free, our RX buffer armed,
 *            TX power 0x37, clock entry + 4 = 0x010A, the slot enables 0x01,
 *            0xC0, 0x16 (0x00F7), 0x4F1314 = 0x0E00. The entries already
 *            handed to the hardware get the link's entry at once
 *            (ctrl_ring_cl_now), and every refill writes it: kind 3 with
 *            the LT_ADDR in bits 4..6, `60L3 4001`. The scans stop. An FHS
 *            with LT_ADDR 0 (the broadcast address) is refused: bit 7 on
 *            again, scanning goes on
 *   exchange the hardware runs the link's slots in those entries (hopping,
 *            ARQN and SEQN, CRC: m5-plan.md 2.2); data slot 1 status
 *            0x4F0142, read only (it clears itself, as for LE): bit 0 (a
 *            packet from the master, armed one shot) clears its enable and
 *            clock entry + 4 back to 0x000A; bits 1, 2, 4: the RX
 *            descriptor's length (+6), packet type (+8) and status word
 *            (+0xA: LLID bits 0..1, the payload header's flow bit 2, the
 *            length bits 3..12) read; a length 0 (POLL and NULL, which the
 *            hardware also writes, section 39) is nothing; a length that
 *            differs from the status's or above 27 bytes (DH1, our largest:
 *            single slot packets only) is dropped; else the payload is
 *            copied to a queue of 16 for the main loop; then +6 = 0 and the
 *            RX flag 0x4F0404 = 0. With the queue full the buffer is held
 *            (the hardware then does not acknowledge, the master sends
 *            again) until the main loop has room. Bits 6, 7: TX buffer 0, 1
 *            done when its +6 reads 0. Bit 5: the no receive counter
 *            reached its limit
 *   transmit one packet at a time through the TX descriptor (0x4F020C = 1, the
 *            buffer after the one 0x4F020E names, type, flags, offset,
 *            length, its flag 0): LMP first as DM1 (type 3) with flags
 *            0x0707, then the L2CAP frames cut into pieces of at most 27
 *            bytes, DM1 up to 17 bytes and DH1 above, flags 0x0506 for the
 *            first piece (LLID 2) and 0x0505 for the others (LLID 1), only
 *            while the master's last flow bit says go
 *   supervision the hardware's no receive counter of data slot 1 (EBRAM
 *            0x4F1318, one step per count, cleared by a packet from the
 *            master; L12): limit 800 from the hit, then the supervision
 *            timeout (default 0x7D00 slots, or the master's
 *            LMP_supervision_timeout) halved, written as the trace (bit 5
 *            off, counter 0, limit, bit 5 on). Bit 5 ends the link with
 *            0x08. Every refill reads the counter: above 800 it arms bit 0
 *            again (clock entry + 4 = 0x010A, the enable, L11). On the unit
 *            the counter goes back to 0 at its limit and bit 5 is reported
 *            only in a count of the link's (m6-plan.md 9.1): our own
 *            backstop ends the link (0x08, why=sup_sw) when the counter
 *            dropped from a value the counts since the last refill would
 *            have brought to the limit (a wrap, not a packet heard)
 *   piconet  0x4F016A bit 0 (enabled at the hit, as BBLib2): the fine counter
 *            of clock entry 1 read; at 0 or 4999, and no such shift in the
 *            last 0x2000 counts, the main loop writes 0x4F090E (0x1386 or
 *            1) and the command 0x4200 or 0x4000 | P << 11
 *            (m5-classic-trace.md 40) *(inferred: a half count shift)*
 *   AFH      (plan 20 M6.2, m6-afh.md; the Core spec Vol 2 Part B 2.6.2.5,
 *            Part C 4.1.4) as slave only; our features offer AFH capable
 *            slave (page 0 byte 4 bit 3). The master's LMP_set_AFH (no
 *            answer on the air; main context, afh_take): its instant (slots,
 *            CLK27..1) halved into counts; not after the piconet clock (clock
 *            entry P + 8) or more than 2^25 counts ahead: the clock plus 5
 *            (BBLib2's late rule). Then the six writes of m6-afh.md 3 in its
 *            order into the set the hardware does not use (set 1 when
 *            0x4F0B00 + 0x10 P bits 12..13 read 1, set 0 in use; else set 0):
 *            + 0 = its bits 12..15 as read | our EBRAM area & 0xFFF (EB_AFH,
 *            the first of BBLib2's three: one classic link); the set's
 *            instant + 4 + 8 s; the map as sent at the area + 0x5A s and the
 *            table of used channels after it (even channels ascending, then
 *            odd ones, a byte each, zeros after the N used; an empty map gives
 *            0, 2, .., 38 and N = 20); the control word + 2 + 8 s without,
 *            then with bit 15 (bits 8..14 N, bit 7 the mode, bits 0..6 (16 x
 *            (instant >> 5) + E) mod N, E the odd bits A1, A3, .., A13 of the
 *            master's LAP: m6-afh.md 4.3, checked on the unit in its 10). A
 *            mode 1 map with fewer than the Core spec's 20 channels (not
 *            empty) is the master's error; BBLib2 has no rule for it and we
 *            take it as sent, so we hop where the master does. Mode 0 while
 *            AFH is off and no map waits: ignored. The link's ring entries
 *            carry first halfword bit 12 (`70L3`) from the ring count of the
 *            instant on, exactly (not BBLib2's lag of 7 to 16 counts;
 *            afh_install says how the instant becomes a ring count), mode 0
 *            clears it from its instant; the entries already handed over are
 *            written again.
 *            A second map before the first instant replaces it (BBLib2 too).
 *            The link's end with AFH on (or a mode 1 map waiting): the block
 *            reset of the prep (+ 2 = + 0xA = 0x3200, + 0 with bit 14); after
 *            a mode 0 took effect none. While AFH is on and no map waits, the
 *            10 ms pass notes the piconet clock: when it wraps (bit 25 set at
 *            the last note, clear now) the map in force goes again into the
 *            other set with the clock plus 5 (BBLib2's wrap rule, m6-afh.md
 *            8). A role switch makes us slave of piconet 1 without AFH state
 *            (as master we never took a map); the phone then sends its map.
 *            As master LMP_set_AFH gets LMP_not_accepted 0x1A as before. Logs
 *            (main context): "own: AFH map <N> channels (mode <m>) set <s>,
 *            instant <counts> (<ahead> counts ahead)" and "@@OWNCL afh t= n=
 *            mode= set= inst=<piconet counts> ahead= late=<0|1>
 *            src=<peer|wrap> map=<20 hex digits, PDU order>"; OWN STATUS
 *            afh=<maps taken from the master> afhn=<N in use, 0 AFH off>
 *   LMP      the main loop answers the master as slave (Core spec Vol 2
 *            Part C; TID of the request): features (page 0: timing accuracy,
 *            EIR, extended features; page 1: no host bits; single slot
 *            packets only, no encryption, no SSP, no role switch, no sniff,
 *            no EDR; AFH capable slave, below), version (CTRL_LL_VERSION,
 *            CTRL_LL_COMPANY, CTRL_LL_SUBVER), name ("TimeBox-Own" in
 *            fragments of 14), host connection request (accepted: the test
 *            build stands in for the host; our LMP_setup_complete follows,
 *            TID 1), timing accuracy (250 ppm, 10 us), clock offset (our
 *            native clock minus the piconet clock, bits 16..2), max slot 1
 *            accepted and more refused, supervision timeout adopted (0
 *            keeps the default), slot offset,
 *            quality of service and page (scan) mode noted or accepted, detach
 *            (the link ends with its reason). LMP_au_rand (no key without a
 *            host), CTRL_KEY_MISSING 0: ends the link with our LMP_detach
 *            0x13, **never LMP_not_accepted 0x06** (key missing, on which a
 *            phone may delete its bond; plan section 5); 1: LMP_not_accepted
 *            0x06, the link stays (Core spec Vol 2 Part C 4.2.1.2).
 *            Encryption, role switch, sniff, hold, park, SCO, power control,
 *            channel classification, SSP: LMP_not_accepted 0x1A (unsupported),
 *            also LMP_set_AFH as master; a legacy pairing
 *            (LMP_in_rand) 0x18 (pairing not allowed); key PDUs out of a
 *            procedure 0x24; an unknown opcode 0x19; extended opcodes the
 *            same with LMP_not_accepted_ext
 *   L2CAP    LLID 2 starts and LLID 1 continues a frame, reassembled up to
 *            CTRL_CL_FRAME bytes by its basic header's length and handed to
 *            ctrl_l2cap.c
 *   end      LMP_detach from the master (its reason, why=peer); ours (OWN
 *            DISCONNECT, why=local, or the au_rand guard, why=guard, only
 *            with CTRL_KEY_MISSING 0) ends it when acknowledged, reason
 *            0x16, or after 2 s; supervision 0x08;
 *            the radio's stop. Then the slot and piconet enables and
 *            0x4F0122 are off, the classic entries idle; classic is over
 *            until the next CLASSIC (scanning does not restart)
 *
 * The handler parts (ctrl_cl_scan_irq, _slot, _pico, _entry, _refill_done,
 * the queue sides) log nothing: events go into a ring of 16 that
 * ctrl_cl_poll prints from the main loop, which also does all LMP and
 * L2CAP work. The state lives in one block from the heap (the .bss has no
 * room), allocated by CLASSIC and freed when classic is over or the radio
 * stops; the counters stay for OWN STATUS.
 *
 * With a host (plan 20 M5.2, CTRL=own HOST=1, CTRL_HCI; m5-plan.md section 3)
 * the same baseband serves BTstack through ctrl_hci.c, which owns the HCI
 * commands and events; this file is the link manager behind them:
 *
 *   address  the unit's own (bt_hw_addr), from ctrl_cl_open at the radio
 *            start; the state block is allocated there and kept until the
 *            radio stops; the host's settings (class of device, local name,
 *            EIR, scan enable, the host feature bits) live in it
 *   slot     data slot 3 (CTRL_CL_SLOT) and its own buffers in the radio
 *            block (CTRL_POOL_CL: RX 340 bytes for a DH5, TX 2 x 28, the
 *            EIR), so the LE link keeps data slot 1 and both run at once;
 *            the slot gets D1..D5 as data slot 2 does for the EIR. That data
 *            slot 3 works as data slot 1 does is *(inferred)*: BBLib2 gives
 *            each link a slot of 1..7 (m5-ring.md 1, registers.md)
 *   scans    Write Scan Enable: page scan (bit 1) and inquiry scan (bit 0)
 *            as M5.1 (inquiry scan alone without the page scan entries);
 *            the EIR packet is the host's EIR cut to the whole structures
 *            that fit a DH1 (27 bytes; none: no EIR bit in the FHS). With a
 *            link up the setting is kept and the scans run again when it
 *            ends (one classic link)
 *   connect  LMP_host_connection_req: HCI Connection Request (the FHS's
 *            class of device); the host's Accept: LMP_accepted and our
 *            LMP_setup_complete (as slave in every case: a host that asks
 *            to become master gets a slave link, no role switch); its
 *            Reject: LMP_not_accepted with its reason and Connection
 *            Complete with it, the master detaches (ours after 2 s if not);
 *            no answer in 5 s (the Core spec's default Connection Accept
 *            Timeout): rejected with 0x10. Setup complete both ways:
 *            Connection Complete (handle 0x0002) and LMP_max_slot 5 (the
 *            master may send DM3, DH3, DM5, DH5 to us)
 *   receive  up to 339 bytes (DH5) into the RX buffer; LMP (at most 17
 *            bytes, DM1) to the queue as before, ACL straight into the HCI
 *            ring from the handler (LLID 2 starts, 1 continues), held (not
 *            acknowledged, the master sends it again) while the ring is full
 *            and while the master's LMP_setup_complete still waits in the
 *            queue (Connection Complete goes up first); data before the
 *            setup is dropped
 *   transmit host ACL packets (CTRL_CL_ACL_N of up to CTRL_CL_ACL_LEN bytes)
 *            cut into DM1 and DH1 pieces as M5.1's frames; Number Of
 *            Completed Packets when a packet's last piece is acknowledged;
 *            held while an encryption procedure pauses ACL (Core spec Vol 2
 *            Part C 4.2.5.1) and before Connection Complete
 *   auth     (Core spec Vol 2 Part C 4.2.1, m5-classic-trace.md 15 to 22)
 *            the master's LMP_au_rand: Link Key Request; the host's key:
 *            SRES = E1(key, AU_RAND, our BD_ADDR), LMP_sres with the
 *            request's transaction ID; its negative reply (or none within
 *            the LMP response timeout), CTRL_KEY_MISSING 0: **LMP_detach
 *            0x13, never LMP_not_accepted 0x06** (the bond safety guard,
 *            m5-plan.md 2.4 and 5); 1: LMP_not_accepted 0x06 with the
 *            request's TID, the link stays (4.2.1.2). Authentication
 *            Requested: Link Key Request; the key: our LMP_au_rand (TID 1,
 *            16 random bytes from LE Rand's source), the master's LMP_sres
 *            checked against E1(key, AU_RAND, its BD_ADDR): Authentication
 *            Complete 0 or 0x05 (the link stays, as BBLib2 and the Core
 *            spec); its LMP_not_accepted: Authentication Complete with its
 *            reason; the negative reply: the pairing below as initiator, or
 *            where it cannot run Authentication Complete 0x18 (no legacy
 *            pairing: HCI 7.1.15 would allow a PIN Code Request without
 *            Simple Pairing), nothing to the master, with either value of
 *            CTRL_KEY_MISSING. A request answered by one key serves
 *            both directions. The ACO of the last authentication either way
 *            is kept with its key for the encryption (COF)
 *   encrypt  (4.2.5) the master's LMP_encryption_mode_req 1 (2 taken as 1,
 *            the Core spec): accepted once an authentication ran or runs,
 *            else 0x24; ACL paused; key size 7..16 accepted, above 16 our
 *            own LMP_encryption_key_size_req 16, below 7 LMP_not_accepted
 *            0x20 (no encryption); LMP_start_encryption_req: Kc = E3(key,
 *            EN_RAND, ACO), reduced to the agreed size, written into the
 *            crypto context of data slot 3 in BBLib2's order (control 0,
 *            Kc' least significant byte first in byte writes, control as it
 *            was, 0x0002, 0x0003: m5-classic-trace.md 18), then LMP_accepted
 *            and HCI Encryption Change. E0 is hardware *(inferred, L16)*.
 *            Mode 0 accepted while encrypted, then LMP_stop_encryption_req:
 *            control 0x0001, 0x0000, LMP_accepted, Encryption Change off.
 *            Set Connection Encryption: our LMP_encryption_mode_req (TID 1),
 *            the master goes on as above; its refusal: Encryption Change
 *            with its reason. LMP_au_rand during the procedure: 0x24
 *            (4.2.5.1). The context is cleared (0x0001, 0x0000) when an
 *            encrypted link ends
 *   features page 0 in ctrl_cl_feat0 (basic rate, 3 and 5 slot packets,
 *            encryption, timing accuracy, role switch (M5.4: for a peer
 *            of our page, below), AFH capable slave (M6.2, AFH above), LE
 *            supported, EIR, simultaneous
 *            LE and BR/EDR, SSP, encapsulated PDU (SSP's public keys need
 *            it), extended features: m5-plan.md decision 2), page 1 the
 *            host's bits (SSP, LE, simultaneous). The master's features
 *            (its LMP_features_req or _res) answer Read Remote Supported
 *            Features at once, else our LMP_features_req (TID 1) asks; the
 *            extended pages through LMP_features_req_ext
 *   pairing  (M5.3) Secure Simple Pairing with P-192 (Core spec Vol 2 Part C
 *            4.2.7, Part H 7; m5-classic-trace.md 23 to 30), Numeric
 *            Comparison, which with our host's NoInputNoOutput is Just
 *            Works. Every PDU of a pairing carries the initiator's TID.
 *            Responder: the phone's LMP_IO_capability_req: IO Capability
 *            Response (its capabilities) and Request to the host; the
 *            host's reply: our LMP_IO_capability_res; its negative reply:
 *            LMP_not_accepted_ext with its reason (CTRL_KEY_MISSING 0: 0x06
 *            sent as 0x18; 1: as given, Vol 4 Part E 7.1.36) and Simple
 *            Pairing Complete with it. Initiator: the host's
 *            Authentication Requested, Link Key Request, its negative reply
 *            (the host's SSP mode on, the peer's SSP bits set, no
 *            encryption): IO Capability Request, the host's reply, our
 *            LMP_IO_capability_req (TID 1), the peer's _res: IO Capability
 *            Response. Then, both roles: the public keys in
 *            LMP_encapsulated_header (1, 1, 48) and three
 *            LMP_encapsulated_payload, each accepted before the next, the
 *            initiator's first (X then Y, each least significant byte first
 *            on the air, most significant first for ctrl_crypto.h); the
 *            responder's commitment Cb = f1(PKbx, PKax, Nb, 0) in
 *            LMP_simple_pairing_confirm, the initiator's nonce Na, the
 *            responder's Nb (both in LMP_simple_pairing_number, each
 *            accepted; the initiator checks Cb first: else
 *            LMP_not_accepted 0x05); User Confirmation Request with g(PKax,
 *            PKbx, Na, Nb) mod 10^6; the host's yes: the initiator's
 *            LMP_DHkey_check Ea = f3(DHKey, Na, Nb, 0, IOcapA, A, B), the
 *            responder checks it (held until its own host said yes and its
 *            DHKey is made), accepts and sends Eb, which the initiator
 *            checks and accepts; a wrong value: LMP_not_accepted 0x05.
 *            Then LK = f2(DHKey, N_master, N_slave, "btlk", master, slave),
 *            Simple Pairing Complete 0, Link Key Notification (type 0x04,
 *            unauthenticated P-192; 0x05 only when both sides can display
 *            and confirm: sp_success), the mutual authentication with LK
 *            (the initiator challenges, the responder answers without
 *            asking the host and challenges back with the initiator's TID);
 *            as initiator our Authentication Complete follows the peer's
 *            half (or 1 s), so the host's encryption request never crosses
 *            it. Failures: a commitment or check value wrong, the peer's
 *            refusal, its LMP_numeric_comparison_failed (or our host's
 *            negative confirmation, which sends it): Simple Pairing
 *            Complete 0x05 (or the peer's reason), Authentication Complete
 *            with it when the host asked, the link stays (Part C 4.2.7.4.1).
 *            A peer public key off the curve (cr_p192_dhkey finds it; or our
 *            own key sent back): no DHKey, the pairing fails at the DHKey
 *            check (as responder we refuse Ea with 0x05; as initiator our
 *            Ea is random, which the peer refuses). Passkey Entry and Out of
 *            Band (by the IO capabilities): LMP_passkey_failed or
 *            LMP_oob_failed right after the IO capability exchange, 0x05.
 *            The phone's LMP_IO_capability_req while encrypted or during an
 *            encryption procedure: 0x24 *(our choice)*; during a pairing:
 *            0x23, but our own IO capability request not yet answered gives
 *            way to the master's (we become the responder). Nothing of a
 *            pairing for 30 s (peer or host): Simple Pairing Complete 0x22.
 *            Host Authentication Requested during a pairing the phone
 *            started: answered by its result. The encryption and
 *            authentication requests during a pairing: 0x24 (from the peer),
 *            0x0C (from the host)
 *   P-192    (m5-plan.md 2.4) in the main loop only (sp_work, the 10 ms
 *            pass), never in the handler, at most one operation per pass,
 *            each timed and reported (@@OWNCL p192 op=keypair|dhkey us=...).
 *            Our key pair (private key: 24 bytes of LE Rand's source, drawn
 *            again if not in 1..n-1) is made at the radio start and again
 *            once a pairing has used it and LMP has been quiet for 1 s, so
 *            a pairing waits only for its DHKey (made when the peer's key is
 *            in and ours has gone out); a pairing that finds no fresh pair
 *            makes one first. The handler acknowledges and polls meanwhile;
 *            LMP waits (30 s allowed)
 *   other    the role switch request as slave: 0x21 (role change not
 *            allowed: we never become master by a switch); hold,
 *            sniff, park: 0x1A; LMP_max_slot_req 1..5 accepted; preferred
 *            and auto rate, QoS, supervision timeout, timing accuracy, clock
 *            offset, detach as M5.1. A request of ours unanswered for 30 s
 *            (the LMP response timeout) ends with 0x22
 *   end      as M5.1, and the host told: Disconnection Complete with the
 *            reason once Connection Complete went up, else Connection
 *            Complete with it (a link the host rejected: nothing more)
 *
 * As master (plan 20 M5.4: the host's Create Connection; m5-classic-trace.md
 * 31 to 39 and 42, the Core spec Vol 2 Part B 8.3, Part C) the link manager
 * above serves both roles; what differs:
 *
 *   page     ctrl_cl_page (main context) in 34.1's order: 0x4F0912 read
 *            first, clock entry 1 + 0x12 cleared, the scan events off, the
 *            EIR slot and the classic slot released, 0x60A0 (the scans'
 *            piconet 1) and its clock event off, our own sync entry as the
 *            access code of piconet 0 (0x4F12CC: we are its master, on our
 *            native clock), data slot 3 set up again (its crypto context
 *            cleared), LT_ADDR 1, the paged device's page scan repetition
 *            mode in 0x4F0910 bits 2..3 and its sync entry at 0x4F12A8, the
 *            clock offset estimate 0x4F0904 (bit 15 off), clock entry 0 reset
 *            (mode 0, fine 0, + 4 = 0x14), 0x4F0122 = 0x0040 (bit 6: the
 *            page response), state PAGE; then 0x4F0912 bits 0..4 (5 R1, 6
 *            R2, 0 R0), the page entries `6013 0003` (kind 3, LT_ADDR 1,
 *            piconet 0, data slot 3) in every count LE does not take, no
 *            scan entries (34.2), and from the 10 ms pass, once the first
 *            page entry is in the ring, the page command 0x0100 (P << 11 |
 *            LT_ADDR << 8)
 *   end      the page timeout (Write Page Timeout's slots, a deadline in the
 *            10 ms pass): Connection Complete 0x04; Create Connection
 *            Cancel: 0x02 (after the answer but before Connection Complete
 *            also our LMP_detach, Core spec Vol 4 Part E 7.1.7); either way
 *            bit 6 off, the page entries idle and the scans run again. The
 *            phone's own page that made a link a moment before our Create
 *            Connection: Connection Complete 0x0B at once (a collision), its
 *            link goes on
 *   response 0x4F0162 bit 6 (handler, page_rsp: 34.3 and 34.4 in one run):
 *            bit 6 off, RX flag B, the no receive counter with the limit
 *            0x3E80 (the default supervision timeout halved), clock entry 0
 *            mode 0 (+ 4 = 0x000A), device state 4, the buffers, TX power
 *            0x37, the slot enables 0xE0 and 0x16 (0x00F6: bit 0 never for a
 *            master, L39); no piconet clock event, no clock shift. The ring:
 *            `6013 0003` in CL_M_RUN of every CL_M_PERIOD counts from the
 *            response (5 of 6, BBLib2's, 35), the rest padded idle `6011`;
 *            the CTRL_LE_GUARD (2) counts before an LE event's lead (LE
 *            advertising, the LE link) padded too (ctrl_cl_guard, M6.4,
 *            m6-plan.md 11.1): an LE entry inside the slave's multi slot
 *            reply cuts it, and the hardware still acknowledges it in our
 *            next packet, so the reply was lost (about 1 % of DH5 replies
 *            with advertising every 250 ms, BBLib2 as well); a reply that
 *            starts 3 counts before the lead ends in time
 *   polling  not ours: the master hardware sends a handed over TX buffer,
 *            and POLL by itself *(inferred: L38; BBLib2 never hands over a
 *            POLL and writes no poll interval)*; our TX as before (DM1, DH1),
 *            the slave's DH3 and DH5 into the 340 byte RX buffer.
 *            Supervision: the counter (any packet from the slave clears it),
 *            bit 5 ends the link with 0x08 as for the slave
 *   setup    the pager's LMP (10 ms pass, ms_*): LMP_features_req,
 *            LMP_version_req, LMP_features_req_ext page 1 (when the slave
 *            has extended features), LMP_host_connection_req, each after the
 *            answer to the one before, all TID 0; the slave's LMP_accepted:
 *            our LMP_setup_complete (TID 0); its LMP_setup_complete too:
 *            Connection Complete 0 and LMP_max_slot 5. Its refusal or the
 *            LMP response timeout: Connection Complete with the reason and
 *            our LMP_detach 0x13. No Connection Request (our host asked)
 *   TID      every transaction we start has TID 0 (OWN_TID: our LMP_detach,
 *            LMP_max_slot, LMP_au_rand, LMP_features_req and _ext, the
 *            encryption mode request, a pairing we start, the setup's
 *            requests), 1 after a role switch made us slave; every answer
 *            the TID of what it answers (Core spec Vol 2 Part C 2.5.1)
 *   encrypt  always the master's key size and start (Part C 4.2.5): after
 *            our mode request is accepted, or after we accept the slave's,
 *            our LMP_encryption_key_size_req 16 with the mode request's TID;
 *            the slave's counter proposal 7..16 accepted, else 0x20 (no
 *            encryption); Kc' = E3(key, EN_RAND of ours, ACO) reduced, written
 *            in 34.6's order (control 0, Kc' by bytes, control, transmit off,
 *            0x0001: receive on) before LMP_start_encryption_req, 0x0003
 *            after the slave's LMP_accepted, then Encryption Change. Stop
 *            (Core spec Vol 2 Part C 4.2.5.4, step 1: the central sends
 *            encrypted and receives plain): 0x0002 before
 *            LMP_stop_encryption_req, 0 after its LMP_accepted (0x0001 until
 *            the unit run of 2026-11-16: the request went out plain while
 *            the phone still decrypted, m5-plan.md 13). A mode request of the slave crossing ours:
 *            0x23 (ours goes on); its start or stop request, clock offset
 *            request, host connection request: 0x24 (only a master sends
 *            them); its LMP_supervision_timeout ignored
 *   pairing  as above, our pairing with TID 0; LK = f2(DHKey, N_master,
 *            N_slave, "btlk", master, slave) with our nonce and address
 *            first; both IO capability requests at once: the slave's gets
 *            LMP_not_accepted_ext 0x23, ours goes on
 *   switch   the role switch (m5-classic-trace.md 43, the Core spec Vol 2
 *            Part C 4.4.2, Part B 8.6.5): the slave may make us its slave,
 *            as BBLib2 lets a phone do it (the master role lost media
 *            packets on device 1, m5-plan.md 13). Our features offer the
 *            role switch (page 0 byte 0 bit 5). The slave's LMP_slot_offset
 *            is only noted; its LMP_switch_req is accepted (LMP_accepted
 *            with its TID) when Create Connection allowed a switch and the
 *            setup is not through yet, after the setup only when the host's
 *            link policy (Write Default Link Policy Settings bit 0) allows
 *            it, else 0x21 (also during a switch); 0x24 while E0 is on or an
 *            encryption or pairing procedure runs (with E0 on the Core spec
 *            wants the encryption paused first, Part C 4.2.5 and 4.4.2, and
 *            we offer no pause; the code is our choice); 0x28 (instant
 *            passed) when its instant is less than CL_SW_MIN counts ahead.
 *            The host's ACL data waits from our LMP_accepted to the end, LMP
 *            from the refill that writes the entries CL_SW_ALL counts before
 *            the instant (about 13 counts before it). The
 *            accept (main context) arms timer 3 for CL_SW_ARM counts before
 *            the instant and gives the link every count from CL_SW_ALL
 *            counts before it (BBLib2's timers 3 and 5: the ring is ours,
 *            so ctrl_cl_entry does what its timer 5 did). Timer 3 (handler,
 *            43.4 in its order): the handed over TX buffers taken back,
 *            nothing more handed over, RX flag B; clock entry 1 as a slave
 *            entry (fine CL_SW_FINE, + 4 = (+ 4 & 0x7F) + CL_SW_MARK, mode
 *            1, flags 1, the LT_ADDR), clock entry 0 (mode 1, flags 1, the
 *            LT_ADDR); 0x4F0122 bit 2, then bits 8, 9; the switch command
 *            (sw_cmd: 0xC14B for LT_ADDR 1) straight to 0x4F08A0 (the handler
 *            must not wait, so ctrl_cmd_write's two count spacing is not
 *            kept here). Bit 2: the new master's FHS, counted; its enable
 *            stays as BBLib2 leaves it (off after CL_SW_FHS_MAX, should
 *            the status not clear). Bit 8, done (handler): bits 2, 8, 9
 *            off, the LT_ADDR read back from clock entry 1 + 0x1C, + 4 =
 *            0x000A, we are the slave of piconet 1: the setup of a page scan
 *            hit (link_setup: mode 1, 0x010A, device state 5, the buffers,
 *            enables 0x00F7, the piconet clock event), the ring's entries
 *            `60L3 4003` at once, a PDU taken back queued again (BBLib2
 *            loses it), every LMP PDU not sent yet with TID 1 (a new
 *            transaction of the slave's; one we started as master and go
 *            on with would keep 0, but sw_req lets no procedure run into a
 *            switch); then (main, before the received LMP: Role Change
 *            comes before a Connection Complete the switch precedes) the
 *            command 0x6080 (piconet 0's entry reset) and its clock event
 *            off, Role Change 0 with role 1 (slave), ACL again, after the
 *            setup LMP_max_slot 5 (TID 1). Bit 9, failed, or our deadline:
 *            no bit 8 or 9 by the refill that writes the instant's count
 *            plus CL_SW_LATE (BBLib2 has no deadline and waits for ever;
 *            ours is twice newconnectionTO and more, so the hardware's own
 *            bit 9 comes first): bits 2, 8, 9 off, clock entry 0 back to a
 *            master entry (+ 0x1C as it was), clock entry 1 + 2 and fine 0,
 *            the TX buffers given back, RX flag B off; then (main) 0x6080,
 *            clock entry 0 as at the page response, 0x60A0 and piconet 1's
 *            clock event off; the link goes on as master, no Role Change
 *            (the host never asked: no Switch Role command). The values
 *            written are BBLib2's (FACT); what each means is *(inferred)*
 *            and each is one constant or sw_cmd. After the switch the link
 *            manager runs as slave (OWN_TID 1, the master's procedures
 *            answered); the pager's setup goes on with our requests as
 *            slave; a later LMP_switch_req (to make us master) gets 0x21
 *
 * The crypto (E1, E3, the reduction, f1, g, f2, f3: ctrl_crypto.c) runs in
 * the main context, in the HCI command or the 10 ms process pass, never in
 * the handler; P-192 only in the pass (above).
 */
#include "platform.h"
#include "ctrl.h"

#if CTRL_OWN
#include "ctrl_reg.h"
#include "bt_addr.h"
#if CTRL_HCI
#include "ctrl_crypto.h"
#endif

#define UL(x) ((unsigned long)(x))	/* the same source runs on the host */
#define K               CTRL_CL_SLOT
#define KE              CTRL_CL_EIR_SLOT
#define P               CTRL_CL_P
#define EN_SLOT         (BB_EN_FIRST + 2U * K)
#define TXF(b)          (BB_TX_FLAGS + 8U * K + 2U * (b))
#define TX_CMD          (BB_TX_FLAGS + 8U * K + 4U)
#define TX_NEXT         (BB_TX_FLAGS + 8U * K + 6U)
#define TXD(b)          (EB_TXDESC + 0x10U * K + 8U * (b))
#define RXF(b)          (BB_RX_FLAGS + 4U * K + 2U * (b))
#define RXD             (EB_RXDESC + 0xCU * K)
#define CNT             (EB_SLOT_CNT + 0xCU * K)	/* no receive counter; + 2 its limit */
#define CLK(o)          (BB_CLK_ENT + 0x20U * P + (o))
#define EN_PICO         (BB_EN_PICO + 2U * P)
#define H1_SCAN         ((P << 14) | K)
#define H1_LINK         ((uint32_t)c->lp << 14 | K)	/* the link's piconet: P as slave, PM */
#define H1_INQ          ((P << 14) | KE)
#define PM              0U		/* the piconet we are master of (M5.4): our native clock */
#define CLKM(o)         (BB_CLK_ENT + 0x20U * PM + (o))
#if CTRL_HCI
#define MASTER()        (c->master)
#else
#define MASTER()        0
#endif
#define OWN_TID         (MASTER() ? 0U : 1U)	/* of a transaction we start (Part C 2.5.1) */
#define CRYPTO          (EB_CRYPTO + 0x28U * K)	/* the crypto context of the classic slot */

#define CL_INQ          0x0003U		/* 0x4F0122 bits 0, 1: inquiry response sent */
#define CL_PAGE_RSP     0x0040U		/* bit 6: the paged device answered (M5.4) */
#define CL_FHS          0x0080U		/* bit 7: the master's FHS (page scan hit) */
#define CL_INQSCAN      0x2000U		/* bit 13: enabled with inquiry scan */
#define SL_MASTER       0x0001U		/* 0x4F0142 bit 0: a packet from the master */
#define SL_RX           0x0016U		/* bits 1, 2, 4 */
#define SL_SUP          0x0020U		/* bit 5: the no receive limit */
#define SL_TX0          0x0040U		/* bit 6 + b: TX buffer b done */

#define PS_IVL          1024U		/* page scan interval 0x0800 slots, in counts */
#define PS_WIN          9U		/* window 0x0012 slots */
#define IS_IVL          2048U		/* inquiry scan interval 0x1000 slots */
#define IS_WIN          9U
#define IS_OFF          512U		/* inquiry windows this far after the page scan's */
#define T0_LEAD         8U		/* the first page scan window after the next refill */
#define LIMIT_HIT       800U		/* no receive limit from the hit (counts) */
#define SUP_DEFAULT     0x7D00U		/* supervision timeout, slots (Core spec default) */
#define REARM           800U		/* bit 0 armed again above this count */
#define SHIFT_HOLD      0x2000U		/* counts between two half count shifts */
#define PKT_MAX         27U		/* DH1, our largest packet (M5.1: either way) */
#ifndef CL_M_RUN			/* build.sh CTRL_DEFS may set it (device experiments, m5-plan.md 14) */
#define CL_M_RUN        5U		/* master: link entries in each period of CL_M_PERIOD */
#endif
#define CL_M_PERIOD     6U		/* counts (m5-classic-trace.md 35, 42: BBLib2's 5 of 6) */
/* the role switch (M5.4, m5-classic-trace.md 43.4; the values BBLib2's, FACT;
 * their meaning *(inferred)*) */
#define CL_SW_FHS       0x0004U		/* 0x4F0122 bit 2: the new master's FHS (we become slave) */
#define CL_SW_DONE      0x0100U		/* bit 8: the switch done */
#define CL_SW_FAIL      0x0200U		/* bit 9: the switch failed */
#define CL_SW_BITS      (CL_SW_FHS | CL_SW_DONE | CL_SW_FAIL)
#define CL_SW_MIN       6U		/* counts: the least lead of an instant we accept (ours) */
#define CL_SW_ARM       2U		/* counts before the instant: the arming (BBLib2's timer 3) */
#define CL_SW_ALL       5U		/* the link in every count from this many counts before the
					 * instant (BBLib2's timer 5) */
#define CL_SW_LATE      40U		/* our deadline: the refill that writes the instant's count
					 * plus this, 32 to 36 counts after the instant (twice
					 * newconnectionTO, 16 counts, and more) */
#define CL_SW_FINE      0x09C4U		/* clock entry 1 fine counter at the arming (half a count?) */
#define CL_SW_MARK      0x0200U		/* added to clock entry 1 + 4, its bits 0..6 kept */
#define CL_SW_FHS_MAX   8U		/* bit 2 seen more often: its enable off */
/* AFH as slave (M6.2, m6-afh.md 3, 4, 8) */
#define AFH_BLK         (BB_AFH + 0x10U * c->lp)	/* the link's piconet block */
#define AFH_LATE        5U		/* counts: a late or wild instant is the clock plus this */
#define AFH_FAR         0x2000000U	/* counts: an instant further ahead is wild (2^25) */
#define AFH_HALF        0x2000000U	/* the upper half of the 26 bit clock (the wrap rule) */
#define AFH_RESET       0x3200U		/* a set's control word at the block reset */
#define AFH_VALID       0x8000U		/* control bit 15 */
#define AFH_BIT         0x1000U		/* ring entry first halfword bit 12 */
#if CTRL_HCI
#define CL_RX           CTRL_POOL_CL	/* the buffers of data slot 3 (ctrl.h) */
#define CL_RX_N         CTRL_POOL_CL_RX_N
#define CL_TX(b)        (CTRL_POOL_CL_TX + (b) * CTRL_POOL_CL_TX_N)
#define EIR_OFF         CTRL_POOL_CL_EIR
#define RX_MAX          339U		/* DH5, the largest basic rate payload we take */
#define FRAME_B         CTRL_CL_ACL_LEN	/* a host ACL packet */
#define FRAME_N         CTRL_CL_ACL_N
#else
#define CL_RX           CTRL_POOL_RX	/* data slot 1's buffers, shared with LE */
#define CL_RX_N         CTRL_POOL_RX_N
#define CL_TX(b)        (CTRL_POOL_TX + (b) * CTRL_POOL_TX_N)
#define EIR_OFF         (CTRL_POOL_TX + 2U * CTRL_POOL_TX_N - 32U)	/* the EIR packet: the last
						 * 32 bytes of TX buffer 1 (a classic packet
						 * uses at most its first 27) */
#define RX_MAX          PKT_MAX
#define FRAME_B         CTRL_CL_FRAME	/* an L2CAP frame of the test responder */
#define FRAME_N         3U
#endif
#define RX_ARM          (0x6000U | CL_RX_N)	/* RX descriptor + 2: armed, the buffer's size
						 * (BBLib2: 0x62A8; bits 0..12 a length, inferred) */
#define DM1_MAX         17U
#define RXQ_N           16U
#define LMPQ_N          8U
#define EV_N            16U
#define LMP_MAX         17U		/* an LMP PDU fits DM1 */

/* LMP opcodes (Core spec Vol 2 Part C 5.2) */
enum {
	LMP_NAME_REQ = 1, LMP_NAME_RES = 2, LMP_ACCEPTED = 3, LMP_NOT_ACCEPTED = 4,
	LMP_CLKOFFSET_REQ = 5, LMP_CLKOFFSET_RES = 6, LMP_DETACH = 7, LMP_IN_RAND = 8,
	LMP_COMB_KEY = 9, LMP_UNIT_KEY = 10, LMP_AU_RAND = 11, LMP_SRES = 12, LMP_TEMP_RAND = 13,
	LMP_TEMP_KEY = 14, LMP_AUTO_RATE = 35, LMP_PREFERRED_RATE = 36, LMP_VERSION_REQ = 37,
	LMP_VERSION_RES = 38, LMP_FEATURES_REQ = 39, LMP_FEATURES_RES = 40, LMP_QOS = 41, LMP_QOS_REQ = 42,
	LMP_MAX_SLOT = 45, LMP_MAX_SLOT_REQ = 46, LMP_TIMING_REQ = 47, LMP_TIMING_RES = 48,
	LMP_SETUP_COMPLETE = 49, LMP_SEMI_KEY = 50, LMP_HOST_CONN_REQ = 51, LMP_SLOT_OFFSET = 52,
	LMP_PAGE_MODE_REQ = 53, LMP_PAGE_SCAN_MODE_REQ = 54, LMP_SUP_TIMEOUT = 55, LMP_ESCAPE4 = 127,
	LMP_ENC_MODE_REQ = 15, LMP_ENC_KEY_SIZE_REQ = 16, LMP_START_ENC_REQ = 17, LMP_STOP_ENC_REQ = 18,
	LMP_SWITCH_REQ = 19, LMP_ENCAPS_HEADER = 61, LMP_ENCAPS_PAYLOAD = 62, LMP_SP_CONFIRM = 63,
	LMP_SP_NUMBER = 64, LMP_DHKEY_CHECK = 65, LMP_SET_AFH = 60,
};
/* extended opcodes (escape 127) */
enum {
	LMPX_ACCEPTED = 1, LMPX_NOT_ACCEPTED = 2, LMPX_FEATURES_REQ = 3, LMPX_FEATURES_RES = 4,
	LMPX_SNIFF_SUB_RES = 22, LMPX_IO_CAP_REQ = 25, LMPX_IO_CAP_RES = 26, LMPX_NUM_FAILED = 27,
	LMPX_PASSKEY_FAILED = 28, LMPX_OOB_FAILED = 29, LMPX_KEYPRESS = 30, LMPX_POWER_RES = 32,
	LMPX_PING_RES = 34, LMPX_LAST = 34,
};

#define ERR_UNKNOWN_LMP  0x19U
#define ERR_UNSUPPORTED  0x1AU
#define ERR_INVALID      0x1EU
#define ERR_PAIRING      0x18U
#define ERR_NOT_ALLOWED  0x24U
#define ERR_SUP_TIMEOUT  0x08U
#define ERR_REMOTE_USER  0x13U
#define ERR_LOCAL_HOST   0x16U
#define ERR_AUTH_FAIL    0x05U
#define ERR_ACCEPT_TO    0x10U
#define ERR_PARAM_VALUE  0x20U
#define ERR_ROLE         0x21U
#define ERR_LMP_TIMEOUT  0x22U
#define ERR_ENC_MODE     0x25U
#define ERR_UNKNOWN_CONN 0x02U
#define ERR_DISALLOWED   0x0CU
#define ERR_INVALID_HCI  0x12U
#define ERR_KEY_MISSING  0x06U
#define ERR_COLLISION    0x23U
#define ERR_HW           0x03U
#define ERR_PAGE_TIMEOUT 0x04U
#define ERR_EXISTS       0x0BU
#define ERR_INSTANT      0x28U

enum { WHY_NONE, WHY_PEER, WHY_LOCAL, WHY_SUP_HW, WHY_SUP_SW, WHY_EST, WHY_GUARD, WHY_STOP,
       WHY_DETACH_TO };
static const char *const why_words[] = {
	"-", "peer", "local", "sup_hw", "sup_sw", "est", "guard", "stop", "detach_to",
};

enum { EV_UP, EV_DOWN, EV_INQ, EV_REFUSED, EV_PICO, EV_SW, EV_MUTE };

#if CTRL_HCI
/* our LMP features (Vol 2 Part C 3.3) with a host (m5-plan.md decision 2):
 * byte 0 bits 0, 1 3 and 5 slot packets, bit 2 encryption, bit 3 slot
 * offset (a switch begins with LMP_slot_offset; BBLib2 offers it, 0x3F, and
 * the phone switched with BBLib2 but not with us without it: m5-plan.md 13),
 * bit 4 timing accuracy, bit 5 role switch (M5.4: the peer of our page may
 * make us its slave; m5-classic-trace.md 43.8); byte 4 bit 3 AFH capable
 * slave (M6.2), bit 6 LE supported (controller);
 * byte 6 bit 0 extended inquiry response, bit 1 simultaneous LE and BR/EDR
 * (controller), bit 3 Secure Simple Pairing (controller), bit 4
 * encapsulated PDU; byte 7 bit 7 extended features. No EDR, eSCO, sniff,
 * hold, park, AFH as master or channel classification, power control,
 * encryption pause, Secure Connections. */
#ifndef CL_FEAT0_B0		/* build.sh CTRL_DEFS may set it: 0x17 offers no role switch (m5-plan.md 14) */
#define CL_FEAT0_B0     0x3FU
#endif
const uint8_t ctrl_cl_feat0[8] = { CL_FEAT0_B0, 0, 0, 0, 0x48, 0, 0x1B, 0x80 };
#define feat0 ctrl_cl_feat0
#define CL_HANDLE       0x0002U		/* the classic link's handle (LE has 0x0001) */
#define LMP_TO_MS       30000U		/* the Core spec's LMP response timeout */
#define ACCEPT_TO_MS    5000U		/* the default Connection Accept Timeout (0x1F40 slots) */
#define REJECT_TO_MS    2000U		/* after our refusal the master detaches; else we do */
#else
/* our LMP features (Vol 2 Part C 3.3): page 0 byte 0 bit 4 timing accuracy,
 * byte 4 bit 3 AFH capable slave (M6.2), byte 6 bit 0 extended inquiry
 * response, byte 7 bit 7 extended features */
static const uint8_t feat0[8] = { 0x10, 0, 0, 0, 0x08, 0, 0x01, 0x80 };
#endif

struct cl_pkt {				/* a packet from the master, for the main loop */
	uint8_t llid, n, type;
	uint8_t b[PKT_MAX];
};

struct cl_lmp {
	uint8_t n;
	uint8_t b[LMP_MAX];
};

struct cl_frame {			/* an L2CAP frame (with a host: an ACL packet) to the master */
	uint16_t n, at;
#if CTRL_HCI
	uint8_t start;			/* it begins an L2CAP PDU */
#endif
	uint8_t b[FRAME_B];
};

struct cl_ev {				/* a handler event for the main loop */
	uint32_t us;
	uint8_t kind, a, b;
};

#if CTRL_HCI
struct cl_cfg {				/* the host's settings, kept across links */
	uint32_t cod;
	uint8_t scan;			/* Write Scan Enable: bit 0 inquiry, bit 1 page scan */
	uint8_t eir_n;			/* the EIR packet: whole structures within a DH1 */
	uint8_t ssp, le, simul;		/* host feature bits (page 1) */
	uint16_t policy;		/* Write Default Link Policy Settings */
	uint8_t eir[PKT_MAX];
	uint8_t name[248];
};

/* encryption procedure states (Core spec Vol 2 Part C 4.2.5) */
enum { ENC_NONE, ENC_W_MODE, ENC_W_SIZE, ENC_W_START, ENC_W_STOP };

struct cl_kp {				/* our P-192 key pair (M5.3), made ahead in the main loop */
	uint8_t priv[24], pub[48];	/* most significant byte first; pub: X, then Y */
	uint8_t ok, used;		/* made; its public key went to a peer (a new pair is due) */
};

/* the steps of a Secure Simple Pairing (Core spec Vol 2 Part C 4.2.7) */
enum { SP_NONE, SP_IO_HOST, SP_IO_PEER, SP_KEYS, SP_NONCES, SP_CHECK };
#define SPF_N_SENT      0x01U		/* our nonce is out */
#define SPF_C_IN        0x02U		/* the responder's commitment is in */
#define SPF_E_SENT      0x04U		/* our DHKey check value is out */
#define SPF_E_IN        0x08U		/* the initiator's check value waits (we respond) */
#define SPF_HDR_IN      0x10U		/* the peer's encapsulated header is in */
#define SP_PK_PDUS      4U		/* our public key: the header and three payloads */
#define AUTH_HOLD_MS    1000U		/* our Authentication Complete after a pairing waits this
					 * long for the peer's half of the mutual authentication */
#define KP_QUIET_MS     1000U		/* a new key pair only after this long without LMP */

/* the pager's LMP setup (M5.4): each request after the answer to the one before */
enum { MS_NONE, MS_START, MS_FEAT, MS_VER, MS_FEATX, MS_HOST, MS_SETUP, MS_DONE };

/* the role switch (M5.4): accepted, timer 3 armed; the hardware armed; bit 8
 * (the main loop's part due); bit 9 or our deadline (the same) */
enum { SW_NONE, SW_WAIT, SW_AT, SW_DONE, SW_FAIL };
enum { SWF_DONE = 1, SWF_BIT9, SWF_LATE };
#endif

struct cl {
#if CTRL_HCI
	struct cl_cfg cfg;		/* first two: not cleared at a new scan */
	struct cl_kp kp;
#endif
	uint32_t state;			/* enum ctrl_cl_state */
	uint32_t disc;
	uint64_t t0_us;			/* the CLASSIC command */
	uint32_t t0;			/* ring count of the first page scan window */
	uint32_t en122, slot_en;	/* our copies of 0x4F0122 and 0x4F0102 */
	uint32_t limit;			/* the no receive limit written (counts) */
	uint32_t sup_slots;		/* the supervision timeout to apply at the setup */
	uint8_t heard, flow, setup_rx, setup_tx, hostconn, setup_done;
	uint8_t tx_busy, tx_buf, tx_lmp, tx_op, rx_held;
	uint8_t det_q, det_sent, det_why;	/* our LMP_detach: queued, handed over; why */
	uint32_t det_c;			/* it gives up at this ring count */
	uint16_t tx_chunk;
	uint8_t shift_req, shift_any;
	uint16_t shift_fine;
	uint32_t shift_c;		/* ring count of the last shift */
	uint32_t now_c;			/* ring count at the last refill */
	uint32_t mute_on, mute_to;	/* OWN MUTE: the link's entries idle until count mute_to */
	uint32_t mute_cnt;		/* the no receive counter when it ended */
	uint32_t cnt_prev, cnt_prev_n;	/* the counter at the last refill and that count (the wrap) */
	struct cl_pkt rxq[RXQ_N];
	uint32_t rxq_w, rxq_r;
	struct cl_lmp lmpq[LMPQ_N];
	uint32_t lmpq_w, lmpq_r;
	struct cl_frame fq[FRAME_N];
	uint32_t fq_w, fq_r;
#if !CTRL_HCI
	uint8_t ra[CTRL_CL_FRAME];	/* the frame being reassembled */
	uint32_t ra_n;
#endif
	struct cl_ev ev[EV_N];
	uint32_t ev_w, ev_r;
	uint8_t page;			/* page scan with the scans (M5.1: always) */
	uint8_t lp;			/* the link's piconet: P as slave, PM as master */
	/* AFH as slave (M6.2): the handler reads afh_on, _pend, _pmode, _rn */
	uint8_t afh_on;			/* ring bit 12 in force (the last instant taken: mode 1) */
	uint8_t afh_pend, afh_pmode;	/* a map written whose instant is not yet behind the ring;
					 * its mode */
	uint8_t afh_used;		/* N of the last map written */
	uint32_t afh_inst;		/* its instant (piconet clock counts) */
	uint32_t afh_rn;		/* the ring count of that instant */
	uint32_t afh_clk;		/* the stored instant: then the piconet clock at the last
					 * pass while AFH is on (the wrap rule) */
	uint8_t afh_map[10];		/* the last map written, as the master sent it */
#if CTRL_HCI
	/* M5.4: our page and the master's link */
	uint8_t master;			/* we are the master (our page, until a role switch) */
	uint8_t pager;			/* our page made the link (the pager's LMP setup) */
	uint8_t allow_rs;		/* Create Connection allowed a role switch */
	uint8_t sw, sw_hw, sw_fhs;	/* SW_*; the hardware was armed; bit 2 seen */
	uint8_t sw_taken;		/* TX buffers taken back at the arming (bit b) */
	uint16_t sw_old1c;		/* clock entry 0 + 0x1C before the arming */
	uint32_t sw_inst, sw_n;		/* the instant: count of our clock, ring count */
	uint8_t ms;			/* MS_*: the pager's LMP setup */
	uint8_t pg_cmd, pg_in;		/* the page command is due; page entries are in the ring */
	uint8_t pg_bd[6];		/* the paged device */
	uint32_t pg_end_ms;		/* the page timeout (ms_now) */
	uint32_t m0;			/* ring count of the page response: the master's periods */
	/* the host side of the link */
	uint8_t hci_req, hci_up, rejected;	/* Connection Request sent; Connection Complete 0
						 * sent; the host refused it (as master: Connection
						 * Complete with an error went up) */
	uint8_t conn_tid;		/* of LMP_host_connection_req */
	uint32_t req_ms, rej_ms;	/* when the request went up; when we refused */
	/* the peer's features */
	uint8_t rf[8], rf1[8], rmax, have_rf, have_rf1;
	uint8_t feat_wait;		/* our LMP_features_req is out */
	int8_t featx_wait;		/* the page of our LMP_features_req_ext, -1 none */
	/* authentication (4.2.1) */
	uint8_t key_req;		/* Link Key Request sent, no reply yet */
	uint8_t claim_want, claim_tid;	/* the master's challenge waits for the key */
	uint8_t verify_want, verify_wait;	/* the host's challenge: waits for the key;
						 * our LMP_au_rand is out */
	uint8_t have_aco;		/* an authentication ended: key and ACO below */
	uint8_t claim_rand[16];
	uint8_t key[16], aco[12];	/* of the last authentication (the encryption's) */
	uint8_t new_key[16];		/* the host's last reply */
	uint8_t ver_sres[4], ver_aco[12];
	/* encryption (4.2.5) */
	uint8_t enc, enc_proc, enc_tid, enc_host, key_size, acl_pause;
	uint8_t enc_want;		/* the mode asked (1 on, 0 off) */
	uint8_t feat_now, featx_now;	/* answers due without LMP: Read Remote (Extended)
					 * Features Complete; 0x1A for a page the peer lacks */
	uint8_t enc_now;		/* Set Connection Encryption to the state in force */
	uint8_t ver_key[16];		/* the key our challenge uses */
	uint8_t verify_host;		/* our challenge answers the host (Authentication Complete) */
	uint32_t lmp_to;		/* ms (ms_now) a request of ours times out, 0 none */
	uint32_t lmp_ms;		/* ms (ms_now) of the last LMP PDU either way */
	/* Secure Simple Pairing (M5.3); every value most significant byte first
	 * (ctrl_crypto.h), turned at the LMP PDUs and HCI */
	uint8_t sp;			/* SP_*, SP_NONE: no pairing */
	uint8_t sp_init, sp_tid;	/* we are the initiator; the initiator's TID */
	uint8_t sp_io[3], sp_rio[3];	/* ours and the peer's: IO capability, OOB, authentication */
	uint8_t sp_tx, sp_acc;		/* PDUs of our public key sent, accepted (SP_PK_PDUS) */
	uint8_t sp_rx;			/* bytes of the peer's public key in */
	uint8_t sp_dh;			/* the DHKey: 0 not yet, 1 made, 2 none (the peer's key is
					 * off the curve) */
	uint8_t sp_conf;		/* the host's confirmation: 0 awaited, 1 yes */
	uint8_t sp_f;			/* SPF_* */
	uint8_t sp_host;		/* the host's Authentication Requested waits for the pairing */
	uint8_t sp_fresh;		/* the new link key answers the peer's next challenge */
	uint8_t sp_back, back_host;	/* we challenge back after that (responder); for the host */
	uint8_t auth_hold;		/* our Authentication Complete waits for the peer's half */
	uint32_t hold_ms;		/* until then */
	uint8_t pk_peer[48];		/* LMP's order while it comes in, then ours */
	uint8_t dh[24], n_own[16], n_peer[16], c_peer[16], e_peer[16];
#endif
};

static struct cl *c;			/* NULL: classic off */
static uint8_t bd[6];			/* our classic BD_ADDR, least significant byte first */
static uint32_t prep_done;		/* the classic prep ran this session */

static struct {				/* of the current or the last classic run */
	uint32_t runs, links, disc, inq, refused, bit0, pico, shifts;
	uint32_t rx, rx_empty, rx_bad, rx_long, rx_held, tx, tx_bytes, tx_lost;
	uint32_t lmp_rx, lmp_tx, lmp_bad, ev_lost, frames_in, ra_bad, frames_out, frames_drop;
	uint32_t limit, sup_slots, reason, why, master_slot_max, tpoll;
	uint8_t peer[6], lt, sr, psm, up;
	uint32_t cod, mclk, clkofs, flags;
	uint32_t setup;			/* setup complete both ways */
	uint32_t afh, afhn;		/* AFH maps taken from the master; N in use (0: off) */
	uint32_t guard;			/* master counts left idle before an LE event (M6.4) */
} cs;

/* Page scan counters since boot (the soak, 2026-11-25 07:08: the 8a paged
 * device 1 for 10 s after its Bluetooth came back on and got no answer;
 * the heartbeat's "hb: own scans" line, ctrl_cl_heartbeat). Windows and
 * entries as the ring asked for them (ctrl_cl_entry), taken: those it gave
 * to LE instead (ctrl_cl_taken), cut: windows with any taken. */
struct ps_count {
	uint32_t starts, fails;		/* scan_start runs, failed ones (main context) */
	uint32_t win, cut, ent, taken;	/* the handler's (the ring refill) */
	uint32_t fhs, refused;		/* FHS events (a page answered), LT_ADDR 0 among them */
	uint32_t n;			/* the last page scan entry's count */
	uint32_t cut_w;			/* win at the last cut */
	uint32_t moved;			/* advertising events moved past a window (ctrl_cl_ps_clear) */
};
static struct ps_count ps;

#if !CTRL_HCI
static const uint8_t own_bd[6] = { BT_BD_ADDR_LSB_FIRST };
static const uint8_t own_le[6] = { BT_LE_ADDR_LSB_FIRST };
#endif

/* ---- the address and the sync word ------------------------------------------------------- */

#if !CTRL_HCI
void ctrl_cl_new_addr(uint32_t seed)
{
	uint32_t s = seed ? seed : 0x7F4A7C15U, i, lap;

	prep_done = 0;			/* a new session: the bring up cleared EBRAM */
	for (;;) {
		for (i = 0; i < 6; i++)
			bd[i] = (uint8_t)(ctrl_rand(&s) >> 24);
		lap = (uint32_t)bd[0] | (uint32_t)bd[1] << 8 | (uint32_t)bd[2] << 16;
		if (lap >= 0x9E8B00U && lap <= 0x9E8B3FU)
			continue;	/* the reserved inquiry access codes */
		if (!memcmp(bd, own_bd, 6) || !memcmp(bd, own_le, 6))
			continue;
		return;
	}
}

const uint8_t *ctrl_cl_addr(void)
{
	return bd;
}
#endif

/*
 * The 64 bit sync word of a LAP (Core spec Vol 2 Part B 6.3.3.1): the LAP
 * with its Barker tail (001101 when a23 is 0, 110010 when 1), the 30 bits
 * XORed with p34..p63 of the overlay, the (64,30) BCH parity of them (the
 * remainder of their product with D^34 by the generator 260534236651
 * octal, bit by bit), the whole XORed with the overlay again.
 */
static uint64_t sync_word(uint32_t lap)
{
	const uint64_t pn = 0x83848D96BBCC54FCULL, g = 0x185713DA9ULL, m = 0x3FFFFFFFFULL;
	uint64_t x, rem = 0;
	uint32_t i, fb;

	x = (lap & 0xFFFFFFU) | (uint64_t)((lap >> 23) & 1U ? 0x13U : 0x2CU) << 24;
	x ^= pn >> 34;
	for (i = 30; i-- > 0;) {
		fb = (uint32_t)((rem >> 33) ^ (x >> i)) & 1U;
		rem = (rem << 1) & m;
		if (fb)
			rem ^= g;
	}
	return (rem | x << 34) ^ pn;
}

/* a 12 byte entry (sync word, UAP, NAP, 0) as six halfwords */
static void put_entry(uint32_t a, uint32_t lap, uint32_t uap, uint32_t nap)
{
	uint64_t s = sync_word(lap);
	uint32_t i;

	for (i = 0; i < 4; i++)
		WR16(a + 2U * i, (uint32_t)(s >> (16U * i)) & 0xFFFFU);
	WR16(a + 8U, (uap & 0xFFU) | (nap & 0xFFU) << 8);
	WR16(a + 0xAU, (nap >> 8) & 0xFFU);
}

/* ---- small helpers ----------------------------------------------------------------------- */

static void ev_line(const struct cl_ev *e);
#if CTRL_HCI
static void lmp_done(void);
#endif

static void ev_put(uint32_t kind, uint32_t a, uint32_t b)
{
	struct cl_ev *e;

	if (c->ev_w - c->ev_r >= EV_N) {
		cs.ev_lost++;
		return;
	}
	e = &c->ev[c->ev_w % EV_N];
	e->us = (uint32_t)uptime_us();
	e->kind = (uint8_t)kind;
	e->a = (uint8_t)a;
	e->b = (uint8_t)b;
	c->ev_w++;
}

static uint32_t ms_of(uint32_t us)
{
	return (us - (uint32_t)c->t0_us) / 1000U;
}

static uint32_t ms_now(void)
{
	return (uint32_t)((uptime_us() - c->t0_us) / 1000U);
}

static void hex_text(char *b, const uint8_t *d, uint32_t n)
{
	static const char hx[] = "0123456789abcdef";
	uint32_t i;

	for (i = 0; i < n; i++) {
		b[2 * i] = hx[d[i] >> 4];
		b[2 * i + 1] = hx[d[i] & 0xFU];
	}
	b[2 * n] = 0;
}

static void mac_text(char *b, const uint8_t *a)
{
	fmt_snprintf(b, 18, "%02lx:%02lx:%02lx:%02lx:%02lx:%02lx", UL(a[5]), UL(a[4]), UL(a[3]),
		     UL(a[2]), UL(a[1]), UL(a[0]));
}

static uint32_t u16le(const uint8_t *b)
{
	return (uint32_t)b[0] | (uint32_t)b[1] << 8;
}

/* the no receive limit of data slot 1 (the trace's order: bit 5 off,
 * counter 0, limit, bit 5 on) */
static void set_limit(uint32_t counts)
{
	c->slot_en &= ~SL_SUP;
	WR16(EN_SLOT, c->slot_en);
	WR16(CNT, 0);
	WR16(CNT + 2U, counts);
	c->slot_en |= SL_SUP;
	WR16(EN_SLOT, c->slot_en);
	c->limit = counts;
	cs.limit = counts;
}

/* ---- AFH: the values (M6.2, m6-afh.md 4; pure, also for the host tests) ------------------------ */

/* the table of used channels of a map (bit n of byte n / 8 is channel n,
 * bit 79 reserved): the even channels ascending, then the odd ones, one byte
 * each, zeros after them; an empty map gives BBLib2's fallback 0, 2, .., 38.
 * Returns N, the entries that count */
uint32_t ctrl_afh_table(const uint8_t map[10], uint8_t tab[79])
{
	uint32_t n = 0, ch, odd;

	memset(tab, 0, 79);
	for (odd = 0; odd < 2; odd++)
		for (ch = odd; ch < 79U; ch += 2)
			if ((map[ch >> 3] >> (ch & 7U)) & 1U)
				tab[n++] = (uint8_t)ch;
	if (!n)
		for (; n < 20U; n++)
			tab[n] = (uint8_t)(2U * n);
	return n;
}

/* the hop kernel's E input (Vol 2 Part B 2.6.2.1): bit i is LAP bit 2i + 1 */
uint32_t ctrl_afh_e(uint32_t lap)
{
	uint32_t e = 0, i;

	for (i = 0; i < 7; i++)
		e |= ((lap >> (2U * i + 1U)) & 1U) << i;
	return e;
}

/* a set's control word without bit 15: N in bits 8..14, the mode in bit 7,
 * (16 x CLK27..7 + E) mod N in bits 0..6 at the instant (in counts, so
 * CLK27..7 is inst >> 5) */
uint32_t ctrl_afh_ctl(uint32_t n, uint32_t mode, uint32_t inst, uint32_t e)
{
	return (n & 0x7FU) << 8 | (mode & 1U) << 7 | (16U * ((inst & CTRL_CLK_MASK) >> 5) + e) % (n ? n : 1U);
}

/* the block reset of piconet p (m6-afh.md 6): both control words 0x3200,
 * + 0 with bit 14 (it does not read back on the unit, m6-afh.md 10) */
static void afh_reset(uint32_t p)
{
	WR16(BB_AFH + 0x10U * p + 2U, AFH_RESET);
	WR16(BB_AFH + 0x10U * p + 0xAU, AFH_RESET);
	WR16(BB_AFH + 0x10U * p, RD16(BB_AFH + 0x10U * p) | 0x4000U);
}

/* ---- the end of the link ------------------------------------------------------------------ */

static void link_end(uint32_t reason, uint32_t why)
{
	if (!c || c->state != CTRL_CL_UP)
		return;
	c->mute_on = 0;
	c->slot_en = 0;
	WR16(EN_SLOT, 0);
	WR16(BB_EN_PICO + 2U * c->lp, 0);
	if (c->afh_on || (c->afh_pend && c->afh_pmode))
		afh_reset(c->lp);	/* AFH on, or a mode 1 map waiting (ours: no set left valid) */
	c->afh_on = c->afh_pend = 0;
	cs.afhn = 0;
	c->en122 = 0;
	WR16(BB_EN_CL, 0);
#if CTRL_HCI
	if (c->enc) {			/* the context off, as BBLib2 at a detach (trace 18) */
		WR16(CRYPTO, 0x0001);
		WR16(CRYPTO, 0x0000);
		c->enc = 0;
	}
#endif
#if CTRL_HCI
	if (c->sw == SW_WAIT)		/* a role switch under way: its timer off */
		WR16(BB_EN_TIMER, RD16(BB_EN_TIMER) & ~TIMER3);
	c->sw = SW_NONE;
#endif
	c->state = CTRL_CL_DONE;
	ctrl_ring_classic(0);
	cs.reason = reason;
	cs.why = why;
	cs.up = 0;
	ev_put(EV_DOWN, reason, why);
#if CTRL_HCI
	if (c->hci_up)
		ctrl_hci_cl_down(reason);
	else if ((c->hci_req || c->pager) && !c->rejected)
		ctrl_hci_cl_conn_done(reason ? reason : 0x1FU, cs.peer);
	c->hci_up = 0;
#endif
}

/* ---- the scans and the page scan hit (handler) ------------------------------------------- */

/* a page scan entry asked for count n: a new window when more than a
 * window's length after the last entry */
static void ps_entry(uint32_t n)
{
	if (ps.ent && n == ps.n)
		return;			/* the same count asked again */
	if (!ps.ent || n - ps.n >= PS_WIN)
		ps.win++;
	ps.ent++;
	ps.n = n;
}

void ctrl_cl_taken(uint32_t n)
{
	if (!c || c->state != CTRL_CL_SCAN || !ps.ent || n != ps.n)
		return;			/* not the page scan entry just asked */
	ps.taken++;
	if (ps.cut_w != ps.win) {
		ps.cut++;
		ps.cut_w = ps.win;
	}
}

/* The soak (m8-plan 11.5): advertising every 250 ms plus 0..10 ms beside page
 * scan windows of 9 counts every 1024 drifts by them slowly, so an event that
 * falls in one window falls in the next few too; the phone's reconnect took a
 * step of 1.28 s for each window cut (up to 5 in a row, 9.1 s). The window
 * stays whole and the event waits until just after it (at most 12 counts more
 * than the advertising delay; a scanner hears it a little later) */
uint32_t ctrl_cl_ps_clear(uint32_t n, uint32_t len)
{
	uint32_t d, o, m;

	if (!c || c->state != CTRL_CL_SCAN || !c->page)
		return n;
	d = n - c->t0;
	if ((int32_t)d < 0) {		/* before the first window, at t0 */
		if ((int32_t)(n + len - c->t0) <= 0)
			return n;
		m = c->t0 + PS_WIN;
	} else {
		o = d % PS_IVL;
		if (o < PS_WIN)
			m = n + PS_WIN - o;		/* it starts in a window */
		else if (o + len > PS_IVL)
			m = n + PS_IVL - o + PS_WIN;	/* it runs into the next one */
		else
			return n;
	}
	ps.moved++;
	return m;
}

uint32_t ctrl_cl_entry(uint32_t n, uint32_t *h1)
{
	uint32_t d;

	if (!c)
		return 0;
	if (c->state == CTRL_CL_UP) {
		if (c->mute_on && (int32_t)(n - c->mute_to) < 0)
			return 0;	/* OWN MUTE: idle, the link's counts unheard both ways */
#if CTRL_HCI
		if (c->master && (n - c->m0) % CL_M_PERIOD >= CL_M_RUN &&
		    !((c->sw == SW_WAIT || c->sw == SW_AT) && (int32_t)(n - c->sw_n) >= -(int32_t)CL_SW_ALL))
			return 0;	/* the master's idle count: padded (not around a switch) */
#endif
		*h1 = H1_LINK;
		/* AFH (M6.2): bit 12 by the mode in force at count n */
		d = c->afh_pend && (int32_t)(n - c->afh_rn) >= 0 ? c->afh_pmode : c->afh_on;
		return 0x6003U | (uint32_t)cs.lt << 4 | (d ? AFH_BIT : 0);
	}
#if CTRL_HCI
	if (c->state == CTRL_CL_PAGE) {
		c->pg_in = 1;		/* the page train: the link's entry (m5-classic-trace.md 35) */
		*h1 = (PM << 14) | K;
		return 0x6003U | (uint32_t)cs.lt << 4;
	}
#endif
	if (c->state != CTRL_CL_SCAN || (int32_t)(n - c->t0) < 0)
		return 0;
	d = n - c->t0;
	if (c->page && d % PS_IVL < PS_WIN) {
		ps_entry(n);
		*h1 = H1_SCAN;
		return 0x6003U;		/* page scan: LT_ADDR 0 */
	}
	if (c->disc && d >= IS_OFF && (d - IS_OFF) % IS_IVL < IS_WIN) {
		if ((d - IS_OFF) % IS_IVL == 0 && !(c->en122 & CL_INQ)) {
			/* before the window: its response events (m5-ring.md 3) */
			WR16(BB_SCAN_1A, 0x1000);
			c->en122 |= CL_INQ;
			WR16(BB_EN_CL, c->en122);
		}
		*h1 = H1_INQ;
		return 0x600AU;
	}
	return 0;
}

uint32_t ctrl_cl_guard(uint32_t n)
{
#if CTRL_HCI
	/* as master, and (plan 20 M8.2) as slave too: a master's multi slot
	 * packet still coming in when an LE event's lead starts may cost the LE
	 * event (device 1: about 1 in 16 app connects during an A2DP stream
	 * never heard the phone's first events, 0x3E; BBLib2 none in 29), and a
	 * packet we do not take the master sends again; not around a role
	 * switch, whose counts stay as they are (as the 5 of 6 rule) */
	if (!c || c->state != CTRL_CL_UP ||
	    ((c->sw == SW_WAIT || c->sw == SW_AT) && (int32_t)(n - c->sw_n) >= -(int32_t)CL_SW_ALL))
		return 0;
	cs.guard++;
	return 1;
#else
	(void)n;
	return 0;		/* without a host we are never master */
#endif
}

/* the slot's buffers at a link's setup (4.3 and 34.4 of the trace): both TX
 * buffers free, our RX buffer armed */
static void bufs_arm(void)
{
	WR16(TXF(0), 1);
	WR16(TXF(1), 1);
	WR16(TXD(0) + 6U, 0);
	WR16(TXD(1) + 6U, 0);
	WR16(RXF(0), 1);
	WR16(RXF(1), 1);
	WR16(RXD + 4U, 0);
	WR16(RXD + 6U, 0);
	WR16(TX_CMD, 0);
	WR16(TX_NEXT, 1);
	WR16(RXD, CL_RX);
	WR16(RXD + 2U, RX_ARM);
	WR16(RXD + 4U, 1);
	WR16(RXF(0), 0);
	WR16(RXF(1), 0);
	WR16(BB_DEVSTATE + 0xCU, 0x0037);
}

/* 4.3 of the trace: the slave's link on piconet P, data slot k */
static void link_setup(void)
{
	WR16(CLK(0), 1);
	WR16(CLK(2), 0);
	WR16(CLK(4), 0x000A);
	WR16(EN_PICO, RD16(EN_PICO) | 1U);
	WR8(BB_DEVSTATE, 0);
	WR8(BB_DEVSTATE, 5);
	WR16(BB_DEVSTATE + 0xAU, 0x8000);
	WR16(BB_DEVSTATE + 8U, 0x3E80);
	bufs_arm();
	WR16(CLK(4), 0x010A);
	c->slot_en |= SL_MASTER;
	WR16(EN_SLOT, c->slot_en);
	c->slot_en |= 0x00C0U;
	WR16(EN_SLOT, c->slot_en);
	c->slot_en |= SL_RX;
	WR16(EN_SLOT, c->slot_en);
	WR16(CNT - 4U, 0x0E00);
	WR16(CNT, 0);
	WR16(EN_SLOT, c->slot_en);
}

static void fhs_hit(void)
{
	uint32_t i, v, fl;
	uint64_t sw = 0;
	uint8_t e[12];

	fl = RD16(EB_FHS_FLAGS);
	ps.fhs++;
	if (!((fl >> 3) & 7U)) {
		/* LT_ADDR 0 is the broadcast address: not a page response for us. The
		 * event acknowledged as always (its enable off), then armed again:
		 * page scanning goes on */
		cs.refused++;
		ps.refused++;
		WR16(BB_EN_CL, c->en122 & ~CL_FHS);
		WR16(BB_EN_CL, c->en122);
		ev_put(EV_REFUSED, fl & 0xFFU, fl >> 8);
		return;
	}
	/* 4.2 of the trace, in its order */
	c->en122 &= ~CL_FHS;
	WR16(BB_EN_CL, c->en122);
	c->en122 &= ~CL_INQSCAN;
	WR16(BB_EN_CL, c->en122);
	WR16(RXF(1), 1);
	WR16(CLK(2), 0);
	for (i = 0; i < 12; i += 2) {
		v = RD16(EB_SYNC_SLOT + 0xCU * P + i);
		e[i] = (uint8_t)v;
		e[i + 1] = (uint8_t)(v >> 8);
	}
	cs.cod = RD32(EB_FHS_COD) & 0xFFFFFFU;
	cs.mclk = RD32(EB_FHS_CLK);
	cs.clkofs = RD16(EB_FHS_CLKOFS);
	cs.flags = fl;
	cs.lt = (uint8_t)((fl >> 3) & 7U);
	cs.sr = (uint8_t)((fl >> 6) & 3U);
	cs.psm = (uint8_t)(fl & 7U);
	WR16(CLK(0x1C), cs.lt);
	WR16(EN_PICO, RD16(EN_PICO) | 1U);
	c->slot_en = 0;
	set_limit(LIMIT_HIT);
	/* the master's BD_ADDR: the LAP from sync word bits 34..57 (the entry's
	 * own bytes, Core spec 6.3.3.1), UAP and NAP after it */
	for (i = 8; i-- > 0;)
		sw = sw << 8 | e[i];
	v = (uint32_t)(sw >> 34) & 0xFFFFFFU;
	cs.peer[0] = (uint8_t)v;
	cs.peer[1] = (uint8_t)(v >> 8);
	cs.peer[2] = (uint8_t)(v >> 16);
	cs.peer[3] = e[8];
	cs.peer[4] = e[9];
	cs.peer[5] = e[10];
	c->lp = P;
	link_setup();
	c->cnt_prev = c->cnt_prev_n = 0;
	c->state = CTRL_CL_UP;
	if (c->en122) {			/* no more inquiry response events */
		c->en122 = 0;
		WR16(BB_EN_CL, 0);
	}
	c->flow = 1;
	cs.links++;
	cs.up = 1;
	ctrl_ring_cl_now();
	ev_put(EV_UP, cs.lt, 0);
}

#if CTRL_HCI
/* M5.4, 34.3 and 34.4 of the trace in one run: the paged device answered
 * (0x4F0162 bit 6): bit 6 off, RX flag B, the no receive counter with the
 * default supervision timeout halved; the master's link on piconet 0:
 * clock entry 0 mode 0 (our native clock, no offset), the device state 4,
 * the buffers, TX power 0x37, the slot enables 0xE0 and 0x16 (0x00F6, bit 0
 * never: L39), 0x4F1314 = 0x0E00; the link's entries at once */
static void page_rsp(void)
{
	c->en122 &= ~CL_PAGE_RSP;
	WR16(BB_EN_CL, c->en122);
	WR16(RXF(1), 1);
	c->slot_en = 0;
	set_limit(SUP_DEFAULT >> 1);
	WR16(CLKM(0), 0);
	WR16(CLKM(2), 0);
	WR16(CLKM(4), 0x000A);
	WR8(BB_DEVSTATE, 0);
	WR8(BB_DEVSTATE, 4);
	WR16(BB_DEVSTATE + 8U, 0x3E80);
	WR16(BB_DEVSTATE + 0xAU, 0x8000);
	bufs_arm();
	c->slot_en |= 0x00E0U;
	WR16(EN_SLOT, c->slot_en);
	c->slot_en |= SL_RX;
	WR16(EN_SLOT, c->slot_en);
	WR16(CNT - 4U, 0x0E00);
	WR16(CNT, 0);
	c->cnt_prev = c->cnt_prev_n = 0;
	c->state = CTRL_CL_UP;
	c->m0 = ctrl_ring_count();
	c->ms = MS_START;		/* the main loop starts the pager's LMP setup */
	c->flow = 1;
	cs.links++;
	cs.up = 1;
	ctrl_ring_cl_now();
	ev_put(EV_UP, cs.lt, 1);
}

/* ---- the role switch, the hardware's side (handler; M5.4, the header) ------------------------ */

/* the switch command (m5-classic-trace.md 43.4: BBLib2's 0xC14B, FACT; the
 * fields *(inferred)*): bits 14..15 11, the old air slot in 11..13 and its
 * LT_ADDR in 8..10, the new air slot in 6..7 and its LT_ADDR in 3..5, bits
 * 0..2 3: we become slave */
static uint32_t sw_cmd(void)
{
	return 0xC000U | PM << 11 | (uint32_t)cs.lt << 8 | P << 6 | (uint32_t)cs.lt << 3 | 3U;
}

void ctrl_cl_timer(void)
{
	uint32_t b;

	if (!c || c->state != CTRL_CL_UP || c->sw != SW_WAIT)
		return;
	/* CL_SW_ARM counts before the instant, in 43.4's order */
	c->sw_taken = 0;
	for (b = 0; b < 2; b++)
		if (!RD16(TXF(b))) {	/* handed over: taken back */
			WR16(TXF(b), 1);
			c->sw_taken |= (uint8_t)(1U << b);
		}
	WR16(RXF(1), 1);
	WR16(CLK(0xE), CL_SW_FINE);
	WR16(CLK(4), (RD16(CLK(4)) & 0x7FU) + CL_SW_MARK);
	WR16(CLK(0), 1);
	WR16(CLK(2), 1);
	WR16(CLK(0x1C), cs.lt);
	c->sw_old1c = (uint16_t)RD16(CLKM(0x1C));
	WR16(CLKM(0), 1);
	WR16(CLKM(2), 1);
	WR16(CLKM(0x1C), cs.lt);
	c->en122 |= CL_SW_FHS;
	WR16(BB_EN_CL, c->en122);
	c->en122 |= CL_SW_DONE | CL_SW_FAIL;
	WR16(BB_EN_CL, c->en122);
	WR16(BB_CMD, sw_cmd());
	c->sw = SW_AT;
	c->sw_hw = 1;
}

/* bit 8: the switch done, we are the slave of piconet 1 (43.4, 43.8) */
static void sw_done(void)
{
	uint32_t lt, i;

	c->en122 &= ~CL_SW_BITS;
	WR16(BB_EN_CL, c->en122);
	lt = RD16(CLK(0x1C)) & 7U;	/* the new master's LT_ADDR, from its FHS (L46) */
	if (lt)
		cs.lt = (uint8_t)lt;
	WR16(CLK(4), 0x000A);
	c->master = 0;
	c->lp = P;
	c->afh_on = c->afh_pend = 0;	/* slave of piconet 1: no map yet (the master took none) */
	if (c->tx_busy) {		/* taken back at the arming: it goes again */
		c->tx_busy = 0;
		if (c->tx_lmp && c->lmpq_w - c->lmpq_r < LMPQ_N)
			c->lmpq_r--;
		else if (c->tx_lmp)
			cs.tx_lost++;
	}
	/* LMP not sent yet goes out from the slave: our transactions TID 1 (the
	 * answers to the old slave's requests have it already; a transaction we
	 * started as master and go on with would keep 0, but none runs: sw_req) */
	for (i = c->lmpq_r; i != c->lmpq_w; i++)
		c->lmpq[i % LMPQ_N].b[0] |= 1U;
	c->rx_held = 0;
	link_setup();
	c->flow = 1;
	c->sw = SW_DONE;
	ctrl_ring_cl_now();
	ev_put(EV_SW, SWF_DONE, c->sw_fhs);
}

/* bit 9 or our deadline: the master link as before (43.4 failure, 43.8) */
static void sw_fail(uint32_t why)
{
	uint32_t b;

	c->en122 &= ~CL_SW_BITS;
	WR16(BB_EN_CL, c->en122);
	if (c->sw == SW_AT) {
		WR16(CLKM(0), 0);
		WR16(CLKM(2), 0);
		WR16(CLKM(0x1C), c->sw_old1c);
		WR16(CLK(2), 0);
		WR16(CLK(0xE), 0);
		for (b = 0; b < 2; b++)
			if ((c->sw_taken >> b) & 1U)
				WR16(TXF(b), 0);	/* given back */
		WR16(RXF(1), 0);
	} else {
		WR16(BB_EN_TIMER, RD16(BB_EN_TIMER) & ~TIMER3);	/* never armed */
	}
	c->sw = SW_FAIL;
	ev_put(EV_SW, why, c->sw_fhs);
}

/* 0x4F0162 with the link up: the switch's bits 2, 8, 9 */
static uint32_t sw_irq(uint32_t s)
{
	uint32_t mine = s & c->en122 & CL_SW_BITS;

	if (!mine || c->sw != SW_AT)
		return mine != 0;
	if ((mine & CL_SW_FHS) && ++c->sw_fhs > CL_SW_FHS_MAX) {
		c->en122 &= ~CL_SW_FHS;	/* a status that does not clear (L47 says it does) */
		WR16(BB_EN_CL, c->en122);
	}
	if (mine & CL_SW_DONE)
		sw_done();
	else if (mine & CL_SW_FAIL)
		sw_fail(SWF_BIT9);
	return 1;
}
#endif

uint32_t ctrl_cl_scan_irq(uint32_t s)
{
	uint32_t mine;

	if (!c)
		return 0;
#if CTRL_HCI
	if (c->state == CTRL_CL_PAGE) {
		mine = s & c->en122 & CL_PAGE_RSP;
		if (mine)
			page_rsp();
		return mine != 0;
	}
	if (c->state == CTRL_CL_UP)
		return sw_irq(s);
#endif
	if (c->state != CTRL_CL_SCAN)
		return 0;
	mine = s & c->en122;
	if (mine & CL_INQ) {
		/* an inquiry response went out: both off until the next window */
		c->en122 &= ~CL_INQ;
		WR16(BB_EN_CL, c->en122);
		cs.inq++;
		ev_put(EV_INQ, 0, 0);
	}
	if (mine & CL_FHS)
		fhs_hit();
	return mine != 0;
}

/* ---- the exchange (handler) ---------------------------------------------------------------- */

/* the TX buffer to fill: the one after the one 0x4F020E names, else the
 * other; -1 neither is free */
static int tx_buffer(void)
{
	uint32_t f0, f1, b;

	WR16(TX_CMD, 1);
	f0 = RD16(TXF(0));
	f1 = RD16(TXF(1));
	b = RD16(TX_NEXT) & 1U ? 0U : 1U;
	if (!(b ? f1 : f0) || RD16(TXD(b) + 6U)) {
		b ^= 1U;
		if (!(b ? f1 : f0) || RD16(TXD(b) + 6U))
			return -1;
	}
	return (int)b;
}

static void tx_start(uint32_t b, const uint8_t *d, uint32_t n, uint32_t type, uint32_t flags)
{
	uint8_t *pool = ctrl_pool();
	uint32_t a = CL_TX(b);

	memcpy(pool + a, d, n);
	ctrl_dcache();
	WR16(TXD(b), type);
	WR16(TXD(b) + 2U, flags);
	WR16(TXD(b) + 4U, a);
	WR16(TXD(b) + 6U, n);
	WR16(TXF(b), 0);
	c->tx_busy = 1;
	c->tx_buf = (uint8_t)b;
}

#if CTRL_HCI
/* host data waits for Connection Complete and while an encryption procedure
 * pauses ACL-U (Core spec Vol 2 Part C 4.2.5.1) */
#define ACL_HOLD()      (!c->hci_up || c->acl_pause || c->sw != SW_NONE)	/* or a switch */
#define FRAME_START(f)  ((f)->start)
#else
#define ACL_HOLD()      0
#define FRAME_START(f)  1
#endif

static void tx_kick(void)
{
	const struct cl_lmp *q;
	const struct cl_frame *f;
	uint32_t n, llid;
	int b;

	if (!c || c->state != CTRL_CL_UP || c->tx_busy)
		return;
#if CTRL_HCI
	/* a role switch: nothing handed over from the refill that writes the
	 * entries CL_SW_ALL counts before the instant (about 13 counts before
	 * it) to its end, and what was is taken back at the arming */
	if (c->sw == SW_AT || (c->sw == SW_WAIT && (int32_t)(c->now_c - c->sw_n) >= -(int32_t)CL_SW_ALL))
		return;
#endif
	if (c->lmpq_r != c->lmpq_w) {
		if ((b = tx_buffer()) < 0)
			return;
		q = &c->lmpq[c->lmpq_r % LMPQ_N];
		tx_start((uint32_t)b, q->b, q->n, 3, 0x0707);	/* DM1, LLID 3 */
		c->tx_lmp = 1;
		c->tx_op = (uint8_t)(q->b[0] >> 1);
		if (c->tx_op == LMP_DETACH)
			c->det_sent = 1;
		c->lmpq_r++;
		return;
	}
	if (c->fq_r == c->fq_w || !c->flow || ACL_HOLD() || (b = tx_buffer()) < 0)
		return;
	f = &c->fq[c->fq_r % FRAME_N];
	n = (uint32_t)f->n - f->at;
	if (n > PKT_MAX)
		n = PKT_MAX;
	llid = f->at || !FRAME_START(f) ? 1U : 2U;
	tx_start((uint32_t)b, f->b + f->at, n, n <= DM1_MAX ? 3U : 4U, 0x0504U | llid);
	c->tx_lmp = 0;
	c->tx_chunk = (uint16_t)n;
}

static void tx_done(uint32_t b)
{
	struct cl_frame *f;

	if (RD16(TXD(b) + 6U) || !c->tx_busy || c->tx_buf != b)
		return;
	c->tx_busy = 0;
	if (c->tx_lmp) {
		if (c->tx_op == LMP_DETACH)
			link_end(ERR_LOCAL_HOST, c->det_why);
		return;
	}
	cs.tx++;
	cs.tx_bytes += c->tx_chunk;
	f = &c->fq[c->fq_r % FRAME_N];
	f->at = (uint16_t)(f->at + c->tx_chunk);
	if (f->at >= f->n && c->fq_r != c->fq_w) {
		c->fq_r++;
		cs.frames_out++;
#if CTRL_HCI
		ctrl_hci_cl_acl_done();	/* Number Of Completed Packets */
#endif
	}
}

static void rx_take(void)
{
	const uint8_t *pool = ctrl_pool();
	struct cl_pkt *q;
	uint32_t len, type, st, llid, plen;

	if (c->rx_held)
		return;			/* the buffer still holds the packet before */
	(void)RD16(RXD);
	len = RD16(RXD + 6U);
	type = RD16(RXD + 8U);
	st = RD16(RXD + 0xAU);
	llid = st & 3U;
	plen = (st >> 3) & 0x3FFU;
	c->heard = 1;
	if (!len) {
		cs.rx_empty++;		/* POLL or NULL (the hardware writes them too) */
	} else if (len != plen || !llid) {
		cs.rx_bad++;
	} else if (len > RX_MAX) {
		cs.rx_long++;
#if CTRL_HCI
	} else if (llid != 3U) {	/* ACL: straight up to the host */
		ctrl_dcache();
		if (!c->hci_up && c->setup_tx && c->rxq_w != c->rxq_r) {
			/* data right after the master's LMP_setup_complete, which waits in
			 * the queue: held until Connection Complete has gone up */
			c->rx_held = 1;
			cs.rx_held++;
			return;
		} else if (!c->hci_up) {
			cs.rx_bad++;	/* data before the setup: dropped */
		} else if (!ctrl_hci_cl_acl_in(llid, pool + CL_RX, len)) {
			c->rx_held = 1;	/* the HCI ring is full: not acknowledged */
			cs.rx_held++;
			return;
		} else {
			c->flow = (uint8_t)((st >> 2) & 1U);
			cs.rx++;
		}
	} else if (len > LMP_MAX) {
		cs.rx_bad++;
#endif
	} else if (c->rxq_w - c->rxq_r >= RXQ_N) {
		c->rx_held = 1;		/* not taken: no acknowledgement until there is room */
		cs.rx_held++;
		return;
	} else {
		c->flow = (uint8_t)((st >> 2) & 1U);
		ctrl_dcache();
		q = &c->rxq[c->rxq_w % RXQ_N];
		q->llid = (uint8_t)llid;
		q->n = (uint8_t)len;
		q->type = (uint8_t)(type & 0xFU);
		memcpy(q->b, pool + CL_RX, len);
		c->rxq_w++;
		cs.rx++;
	}
	WR16(RXD + 6U, 0);
	WR16(RXF(0), 0);
}

void ctrl_cl_slot(uint32_t s)
{
	if (!c || c->state != CTRL_CL_UP)
		return;
	if (s & SL_MASTER) {
		c->heard = 1;
		cs.bit0++;
		if (c->slot_en & SL_MASTER) {
			c->slot_en &= ~SL_MASTER;
			WR16(EN_SLOT, c->slot_en);
			WR16(CLK(4), 0x000A);
		}
	}
	if (s & SL_RX)
		rx_take();
	if (s & SL_TX0)
		tx_done(0);
	if (s & (SL_TX0 << 1))
		tx_done(1);
	if ((s & SL_SUP) && c->state == CTRL_CL_UP) {
		c->slot_en &= ~SL_SUP;
		WR16(EN_SLOT, c->slot_en);
		link_end(ERR_SUP_TIMEOUT, c->heard ? WHY_SUP_HW : WHY_EST);
		return;
	}
	tx_kick();
}

void ctrl_cl_pico(uint32_t s)
{
	uint32_t f;

	if (!c || c->state != CTRL_CL_UP || !(s & 1U) || MASTER())
		return;			/* (as master never enabled: our own clock) */
	cs.pico++;
	f = RD16(CLK(0xE));
	if ((f != 0 && f != 4999U) || c->shift_req ||
	    (c->shift_any && (int32_t)(c->now_c - c->shift_c) < (int32_t)SHIFT_HOLD))
		return;
	c->shift_req = 1;
	c->shift_fine = (uint16_t)f;
	c->shift_any = 1;
	c->shift_c = c->now_c;
	ev_put(EV_PICO, f ? 1U : 0U, 0);
}

void ctrl_cl_refill_done(uint32_t n)
{
	uint32_t cnt;

	if (!c || c->state != CTRL_CL_UP)
		return;
	c->now_c = n;
	if (c->afh_pend && (int32_t)(n - c->afh_rn) >= (int32_t)CTRL_RING_N) {
		/* the instant's count and every entry before it are behind the ring
		 * (ctrl_ring_cl_now rewrites only entries after it): the mode in force */
		c->afh_on = c->afh_pmode;
		c->afh_pend = 0;
		cs.afhn = c->afh_on ? c->afh_used : 0;
	}
	cnt = RD16(CNT);
	if (cnt > REARM && !(c->slot_en & SL_MASTER) && !MASTER()) {
		WR16(CLK(4), 0x010A);	/* looking for the master again (L11) */
		c->slot_en |= SL_MASTER;
		WR16(EN_SLOT, c->slot_en);
	}
	/* our backstop: the counter goes back to 0 at its limit and bit 5 is
	 * reported only in a count of the link's (unit, m6-plan.md 9.1), so a
	 * drop from a value that the counts since the last refill would have
	 * brought to the limit is the limit reached, not a packet heard (a
	 * packet in those last few counts is taken for the limit too) */
	if (cnt < c->cnt_prev && c->cnt_prev + (n - c->cnt_prev_n) >= c->limit) {
		link_end(ERR_SUP_TIMEOUT, c->heard ? WHY_SUP_SW : WHY_EST);
		return;
	}
	c->cnt_prev = cnt;
	c->cnt_prev_n = n;
	if (c->mute_on && (int32_t)(n - c->mute_to) >= 0) {
		c->mute_on = 0;		/* the mute over, the link still up */
		c->mute_cnt = cnt;
		ev_put(EV_MUTE, 0, 0);	/* (the event's fields are bytes) */
	}
	if (c->det_q && (int32_t)(n - c->det_c) > 0)
		link_end(ERR_LOCAL_HOST, WHY_DETACH_TO);
#if CTRL_HCI
	else if ((c->sw == SW_WAIT || c->sw == SW_AT) && (int32_t)(n - c->sw_n) >= (int32_t)CL_SW_LATE)
		sw_fail(SWF_LATE);	/* our deadline: no bit 8 or 9 */
#endif
}

uint32_t ctrl_cl_mute(uint32_t s)
{
	uint32_t k;

	if (!ctrl_cl_link_up())
		return 0;
	k = crit_enter();
	c->mute_to = c->now_c + s * 800U;
	c->mute_on = 1;
	crit_exit(k);
	return 1;
}

uint32_t ctrl_cl_link_up(void)
{
	return c && c->state == CTRL_CL_UP;
}

uint32_t ctrl_cl_on(void)
{
	return c && (c->state == CTRL_CL_SCAN || c->state == CTRL_CL_UP || c->state == CTRL_CL_PAGE);
}

#if !CTRL_HCI
uint32_t ctrl_cl_slot_busy(void)
{
	return ctrl_cl_on();
}
#endif

uint32_t ctrl_cl_state(void)
{
	return c ? c->state : CTRL_CL_OFF;
}

/* ---- the setup (main context) -------------------------------------------------------------- */

#if CTRL_HCI
#define COD             (c->cfg.cod)	/* the host's class of device */
#else
#define COD             CTRL_CL_COD
#endif

/* the classic rows the M2 bring up leaves out (m2-recipe.md B15, B16, C10,
 * C13, C14, C33), for piconet 1 */
static uint32_t prep(void)
{
	afh_reset(P);
	if (!ctrl_cmd_write(0x6080U | P << 5))
		return 0;
	WR16(CLK(0xE), 0);
	put_entry(EB_SYNC_OWN, (uint32_t)bd[0] | (uint32_t)bd[1] << 8 | (uint32_t)bd[2] << 16, bd[3],
		  (uint32_t)bd[4] | (uint32_t)bd[5] << 8);
	WR16(EB_COD, COD & 0xFFFFU);
	WR16(EB_COD + 2U, COD >> 16);
	put_entry(EB_SYNC_GIAC, 0x9E8B33U, 0, 0);
	WR16(BB_SCANMODE, 0);
	WR16(BB_SCANMODE, 0x0004);
	WR16(BB_SCANMODE, 0x0024);
	prep_done = 1;
	return 1;
}

/* D1..D5 for data slot k (the EIR's; with a host also the link's: data slot
 * 1 is the LE side's, ctrl_slot_setup) */
static uint32_t slot_setup(uint32_t k)
{
	uint32_t a;

	for (a = EB_CRYPTO + 0x28U * k; a < EB_CRYPTO + 0x28U * (k + 1U); a += 4)
		WR32(a, 0);
	WR16(BB_TX_FLAGS + 8U * k, 1);
	WR16(BB_TX_FLAGS + 8U * k + 2U, 1);
	WR16(EB_TXDESC + 0x10U * k + 6U, 0);
	WR16(EB_TXDESC + 0x10U * k + 0xEU, 0);
	WR16(BB_RX_FLAGS + 4U * k, 1);
	WR16(BB_RX_FLAGS + 4U * k + 2U, 1);
	WR16(EB_RXDESC + 0xCU * k + 4U, 0);
	WR16(EB_RXDESC + 0xCU * k + 6U, 0);
	WR16(BB_LINK_MASK, RD16(BB_LINK_MASK) | 1U << k);
	return ctrl_cmd_write(0x7000U + 0x100U * k);
}

/* the clock entry of piconet 1 for a scan: mode 1, flags | f, + 4 = 0x14 */
static void scan_entry(uint32_t f)
{
	WR16(CLK(0), 1);
	WR16(CLK(0xE), 0);
	WR16(CLK(2), f);
	WR16(CLK(4), 0x0014);
}

/* m5-classic-trace.md 3.1, the trace's order */
static uint32_t scan_setup(uint32_t disc)
{
#if CTRL_HCI
	const uint8_t *eir = c->cfg.eir;
	const uint32_t eir_n = c->cfg.eir_n;
#else
	static const uint8_t eir[] = { 12, 0x09, 'T', 'i', 'm', 'e', 'B', 'o', 'x', '-', 'O', 'w', 'n' };
	const uint32_t eir_n = sizeof(eir);
#endif
	uint8_t *pool = ctrl_pool();
	uint32_t flags = 0, v;

#if CTRL_HCI
	if (!slot_setup(K))
		return 0;
#else
	if (!ctrl_slot_setup())
		return 0;
#endif
	if (disc) {
		WR16(BB_SCAN_F4, 0x0010);
		WR16(BB_SCAN_16 + 2U, 0x2400);
		WR16(BB_SCAN_16, 0x2400);
		WR16(BB_SCAN_F6, 0);
		WR16(BB_PAGE_090A, 0);
		scan_entry(0);
		v = RD16(BB_SCANMODE);
		WR16(BB_SCANMODE, v & ~1U);
		if (!slot_setup(KE))
			return 0;
		if (eir_n) {
			WR16(BB_SCANMODE, v | 1U);	/* the EIR follows the FHS response */
			flags = 0x0002;
			WR16(CLK(2), flags);
			WR16(BB_TX_FLAGS + 8U * KE, 1);
			WR16(BB_TX_FLAGS + 8U * KE + 2U, 1);
			WR16(EB_TXDESC + 0x10U * KE + 6U, 0);
			WR16(EB_TXDESC + 0x10U * KE + 0xEU, 0);
			WR16(BB_TX_FLAGS + 8U * KE + 4U, 0);
			WR16(BB_TX_FLAGS + 8U * KE + 6U, 1);
			memcpy(pool + EIR_OFF, eir, eir_n);
			ctrl_dcache();
			WR16(EB_TXDESC + 0x10U * KE, 4);	/* DH1 */
			WR16(EB_TXDESC + 0x10U * KE + 2U, 0x0002);
			WR16(EB_TXDESC + 0x10U * KE + 4U, EIR_OFF);
			WR16(EB_TXDESC + 0x10U * KE + 6U, eir_n);
			WR16(BB_TX_FLAGS + 8U * KE, 0);
		}
		c->en122 |= CL_INQSCAN;
		WR16(BB_EN_CL, c->en122);
	}
	if (!c->page)
		return 1;		/* inquiry scan alone (a host's scan enable 1) */
	scan_entry(flags | 1U);
	v = RD16(BB_SCANMODE) & ~0x000CU;
	WR16(BB_SCANMODE, v);
	WR16(BB_SCANMODE, v | 0x0004U);		/* R1: window below the interval */
	c->en122 |= CL_FHS;
	WR16(BB_EN_CL, c->en122);
	if (!ctrl_cmd_write(0x2000U | P << 11))
		return 0;
	WR16(BB_SCAN_1A, 0x1000);
	return 1;
}

#if !CTRL_HCI
uint32_t ctrl_cl_start(uint32_t disc)
{
	struct cl *n;
	uint32_t s, runs = cs.runs;

	ctrl_cl_halt();
	n = mem_alloc(sizeof(*n));
	if (!n)
		return 2;
	memset(n, 0, sizeof(*n));
	n->disc = disc;
	n->page = 1;
	n->flow = 1;
	n->sup_slots = SUP_DEFAULT;
	n->t0_us = uptime_us();
	memset(&cs, 0, sizeof(cs));
	cs.runs = runs + 1U;
	cs.disc = disc;
	cs.sup_slots = SUP_DEFAULT;
	/* the handler sees it from here on (the FHS enable comes with the setup);
	 * the ring asks for entries only after ctrl_ring_classic below */
	s = crit_enter();
	n->state = CTRL_CL_SCAN;
	c = n;
	crit_exit(s);
	ctrl_l2_reset();
	if ((!prep_done && !prep()) || !scan_setup(disc))
		return 0;
	s = crit_enter();
	c->t0 = ctrl_ring_count() + T0_LEAD;
	crit_exit(s);
	ctrl_ring_classic(1);
	return 1;
}

void ctrl_cl_scan_stop(void)
{
	uint32_t s = crit_enter();

	if (c && c->state == CTRL_CL_SCAN) {
		c->en122 = 0;
		WR16(BB_EN_CL, 0);
		c->state = CTRL_CL_DONE;
		ctrl_ring_classic(0);
	}
	crit_exit(s);
}

#endif

void ctrl_cl_halt(void)
{
	uint32_t s = crit_enter(), up = c && c->state == CTRL_CL_UP;
	struct cl *o = c;
	struct cl_ev e;

	if (up) {			/* the radio stopped under the link */
		cs.reason = 0;
		cs.why = WHY_STOP;
		cs.up = 0;
	}
	crit_exit(s);
	if (up) {
		e.us = (uint32_t)uptime_us();
		e.kind = EV_DOWN;
		e.a = 0;
		e.b = WHY_STOP;
		ev_line(&e);
	}
	s = crit_enter();
	c = 0;
	crit_exit(s);
	if (o)
		mem_free(o);
}

/* ---- the link manager (main context) ----------------------------------------------------- */

static void lmp_line(const char *dir, const uint8_t *b, uint32_t n)
{
	char hex[2 * LMP_MAX + 1];
	uint32_t op = b[0] >> 1;

	hex_text(hex, b, n > LMP_MAX ? LMP_MAX : n);
	if (op == LMP_ESCAPE4 && n >= 2)
		log_bare("@@OWNCL lmp t=%lu dir=%s op=%lu/%lu tid=%lu pdu=%s", UL(ms_now()), dir, UL(op),
			 UL(b[1]), UL(b[0] & 1U), hex);
	else
		log_bare("@@OWNCL lmp t=%lu dir=%s op=%lu tid=%lu pdu=%s", UL(ms_now()), dir, UL(op),
			 UL(b[0] & 1U), hex);
}

/* one LMP PDU queued (op is the opcode, b[0] gets the TID) */
static void lmp_send(uint32_t op, uint32_t tid, const uint8_t *par, uint32_t n)
{
	struct cl_lmp *q;
	uint32_t s;
	uint8_t b[LMP_MAX];

	b[0] = (uint8_t)(op << 1 | (tid & 1U));
	if (n > LMP_MAX - 1U)
		n = LMP_MAX - 1U;
	memcpy(b + 1, par, n);
	s = crit_enter();
	if (!c || c->state != CTRL_CL_UP || c->lmpq_w - c->lmpq_r >= LMPQ_N) {
		crit_exit(s);
		cs.lmp_bad++;
		return;
	}
	q = &c->lmpq[c->lmpq_w % LMPQ_N];
	q->n = (uint8_t)(n + 1U);
	memcpy(q->b, b, n + 1U);
	c->lmpq_w++;
	tx_kick();
	crit_exit(s);
	cs.lmp_tx++;
#if CTRL_HCI
	c->lmp_ms = ms_now();
#endif
	lmp_line("tx", b, n + 1U);
}

static void accepted(uint32_t op, uint32_t tid)
{
	uint8_t p = (uint8_t)op;

	lmp_send(LMP_ACCEPTED, tid, &p, 1);
}

static void not_accepted(uint32_t op, uint32_t tid, uint32_t reason)
{
	uint8_t p[2] = { (uint8_t)op, (uint8_t)reason };

	lmp_send(LMP_NOT_ACCEPTED, tid, p, 2);
}

static void not_accepted_ext(uint32_t esc, uint32_t ext, uint32_t tid, uint32_t reason)
{
	uint8_t p[4] = { LMPX_NOT_ACCEPTED, (uint8_t)esc, (uint8_t)ext, (uint8_t)reason };

	lmp_send(LMP_ESCAPE4, tid, p, 4);
}

/* our LMP_detach: the link ends when it is acknowledged, or after 2 s */
static void detach(uint32_t reason, uint32_t why)
{
	uint8_t r = (uint8_t)reason;
	uint32_t s = crit_enter(), ok = c && c->state == CTRL_CL_UP && !c->det_q;

	if (ok) {
		c->det_q = 1;
		c->det_why = (uint8_t)why;
		c->det_c = ctrl_ring_count() + CTRL_CL_DETACH_COUNTS;
	}
	crit_exit(s);
	if (ok)
		lmp_send(LMP_DETACH, OWN_TID, &r, 1);
}

static void setup_check(void)
{
	uint32_t s;

	if (!c->setup_rx || !c->setup_tx || c->setup_done)
		return;
	c->setup_done = 1;
	cs.setup = 1;
	s = crit_enter();
	if (c->state == CTRL_CL_UP)
		set_limit(c->sup_slots >> 1);
	crit_exit(s);
	log_bare("@@OWNCL setup t=%lu supto=%lu limit=%lu", UL(ms_now()), UL(c->sup_slots),
		 UL(c->sup_slots >> 1));
#if CTRL_HCI
	{
		uint8_t m = 5;

		s = crit_enter();
		c->hci_up = c->state == CTRL_CL_UP;
		crit_exit(s);
		if (!c->hci_up)
			return;
		if (c->pager) {
			c->ms = MS_DONE;
			lmp_done();
		}
		ctrl_hci_cl_conn_done(0, cs.peer);
		/* the peer may send packets of up to 5 slots to us (DM3, DH3, DM5,
		 * DH5: the RX buffer takes 339 bytes); after setup, as the Core spec
		 * allows and BBLib2 does (m5-classic-trace.md 17.1, 33.1) */
		lmp_send(LMP_MAX_SLOT, OWN_TID, &m, 1);
	}
#endif
}

/* the clock offset (Core spec Vol 2 Part C 4.3.1): the slave's native clock
 * minus the piconet clock, bits 16..2 (two equal native reads around the
 * piconet clock's) */
static uint32_t clk_offset(void)
{
	uint32_t a, p, b, i;

	for (i = 0; i < 4; i++) {
		a = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		p = RD32(CLK(8)) & CTRL_CLK_MASK;
		b = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		if (a == b)
			break;
	}
	return (a - p) & 0x7FFFU;
}

/* ---- AFH as slave (M6.2, main context; the header) ------------------------------------------ */

/* the link's piconet clock and our native clock read in the same native
 * count (two equal native reads around it, as clk_offset); returns the
 * piconet clock minus the native one, in counts */
static uint32_t afh_clocks(uint32_t *pclk)
{
	uint32_t a, p, b, i;

	for (i = 0; i < 4; i++) {
		a = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		p = RD32(BB_CLK_ENT + 0x20U * c->lp + 8U) & CTRL_CLK_MASK;
		b = RD32(BB_CLOCK) & CTRL_CLK_MASK;
		if (a == b)
			break;
	}
	*pclk = p;
	return (p - a) & CTRL_CLK_MASK;
}

/*
 * One map into the block (m6-afh.md 3, its order) with its instant inst in
 * piconet counts; the ring's bit 12 follows the mode from the instant's
 * count on. The instant becomes a ring count through our native clock: the
 * ring and ctrl_ring_count_at count native counts (0x4F0808), the instant is
 * a count of the piconet clock (the master's, as clock entry P runs it).
 * Both advance one count per 1.25 ms, so their difference ofs (afh_clocks)
 * stays as it is for the link (a half count shift moves only the fine
 * counter: m5-classic-trace.md 40), and the instant runs in native count
 * inst - ofs, whose ring count ctrl_ring_count_at gives. The one thing
 * not exact is below a count: the two clocks' counts do not start at the
 * same moment, so the read gives ofs or ofs + 1 and bit 12 comes with
 * either native count that overlaps the instant's piconet count (the
 * host model has no such phase: there it is exact). The entries already
 * handed over are written again (ctrl_ring_cl_now), so even an instant 5
 * counts ahead is met.
 */
static void afh_install(const uint8_t map[10], uint32_t mode, uint32_t inst, uint32_t pclk, uint32_t ofs,
			uint32_t late, uint32_t peer)
{
	const uint32_t lap = (uint32_t)cs.peer[0] | (uint32_t)cs.peer[1] << 8 | (uint32_t)cs.peer[2] << 16;
	uint8_t tab[79];
	char hex[21];
	uint32_t v, s, a, n, i, rn, k, ahead = (inst - pclk) & CTRL_CLK_MASK;

	rn = ctrl_ring_count_at((inst - ofs) & CTRL_CLK_MASK);
	n = ctrl_afh_table(map, tab);
	v = RD16(AFH_BLK);
	s = ((v >> 12) & 3U) == 1U ? 1U : 0U;	/* 1: set 0 in use (the unit, m6-afh.md 10) */
	a = EB_AFH + 0x5AU * s;
	WR16(AFH_BLK, (v & 0xF000U) | (EB_AFH & 0xFFFU));
	WR32(AFH_BLK + 4U + 8U * s, inst);
	for (i = 0; i < 10; i++)
		WR8(a + i, map[i]);
	for (i = 0; i < 79; i++)
		WR8(a + 10U + i, tab[i]);
	v = ctrl_afh_ctl(n, mode, inst, ctrl_afh_e(lap));
	WR16(AFH_BLK + 2U + 8U * s, v);
	WR16(AFH_BLK + 2U + 8U * s, v | AFH_VALID);
	k = crit_enter();
	if (c->state == CTRL_CL_UP) {
		if (c->afh_pend && (int32_t)((pclk - c->afh_inst) << 6) >= 0)
			c->afh_on = c->afh_pmode;	/* the map before took effect already */
		c->afh_pend = 1;
		c->afh_pmode = (uint8_t)mode;
		c->afh_inst = inst;
		c->afh_rn = rn;
		c->afh_clk = inst;
		c->afh_used = (uint8_t)n;
		if (map != c->afh_map)
			memcpy(c->afh_map, map, 10);
		ctrl_ring_cl_now();
	}
	crit_exit(k);
	if (peer)
		cs.afh++;
	hex_text(hex, map, 10);
	log_printf("own: AFH map %lu channels (mode %lu) set %lu, instant %07lx (%lu counts ahead)%s", UL(n),
		   UL(mode), UL(s), UL(inst), UL(ahead), peer ? "" : ", again at the clock's wrap");
	log_bare("@@OWNCL afh t=%lu n=%lu mode=%lu set=%lu inst=%07lx ahead=%lu late=%lu src=%s map=%s",
		 UL(ms_now()), UL(n), UL(mode), UL(s), UL(inst), UL(ahead), UL(late), peer ? "peer" : "wrap",
		 hex);
}

/* the master's LMP_set_AFH (Part C 4.1.4: instant, mode, map; no answer) */
static void afh_take(const uint8_t *b, uint32_t n)
{
	uint32_t inst, mode, pclk, ofs, ahead, late, k, on;

	if (n < 16 || b[5] > 1U) {
		cs.lmp_bad++;
		return;
	}
	mode = b[5];
	k = crit_enter();
	on = c->afh_on || (c->afh_pend && c->afh_pmode);
	crit_exit(k);
	if (!mode && !on)
		return;			/* AFH off already: nothing to switch off (BBLib2 too) */
	inst = ((u16le(b + 1) | u16le(b + 3) << 16) >> 1) & CTRL_CLK_MASK;
	ofs = afh_clocks(&pclk);
	ahead = (inst - pclk) & CTRL_CLK_MASK;
	late = !ahead || ahead > AFH_FAR;
	if (late)
		inst = (pclk + AFH_LATE) & CTRL_CLK_MASK;
	afh_install(b + 6, mode, inst, pclk, ofs, late, 1);
}

/* the 10 ms pass (m6-afh.md 8): while AFH is on and no map waits, the
 * stored instant follows the piconet clock; when the clock wraps past 2^26
 * the map in force goes again into the other set, 5 counts ahead */
static void afh_wrap(void)
{
	uint32_t k = crit_enter(), on = c->state == CTRL_CL_UP && c->afh_on && !c->afh_pend, pclk, ofs, was;

	crit_exit(k);
	if (!on)
		return;
	ofs = afh_clocks(&pclk);
	was = c->afh_clk;
	c->afh_clk = pclk;
	if ((was & AFH_HALF) && !(pclk & AFH_HALF))
		afh_install(c->afh_map, 1, (pclk + AFH_LATE) & CTRL_CLK_MASK, pclk, ofs, 0, 0);
}

/* opcodes of features we do not offer (Vol 2 Part C 5.2): encryption 15..18,
 * role switch 19, hold 20, 21, sniff and park 23..25, the park beacon PDUs
 * and power control 27..34, SCO 43, 44, the test mode, the key size mask,
 * AFH (as master; as slave lmp_rx takes LMP_set_AFH) and Secure Simple
 * Pairing 56..65 */
static uint32_t unsupported(uint32_t op)
{
	return (op >= 15U && op <= 21U) || (op >= 23U && op <= 25U) || (op >= 27U && op <= 34U) ||
	       op == 43U || op == 44U || (op >= 56U && op <= 65U);
}

static void lmp_ext(const uint8_t *b, uint32_t n, uint32_t tid)
{
	uint32_t ext = b[1], page;
	uint8_t r[11];

	if (ext == LMPX_FEATURES_REQ) {
		if (n < 12) {
			cs.lmp_bad++;
			return;
		}
		page = b[2];
		memset(r, 0, sizeof(r));
		r[0] = LMPX_FEATURES_RES;
		r[1] = (uint8_t)page;
		r[2] = 1;			/* max page: page 1 holds the host bits, all clear */
		if (page == 0)
			memcpy(r + 3, feat0, 8);
		lmp_send(LMP_ESCAPE4, tid, r, 11);
		return;
	}
	if (ext == LMPX_ACCEPTED || ext == LMPX_NOT_ACCEPTED || ext == LMPX_FEATURES_RES ||
	    ext == LMPX_SNIFF_SUB_RES || ext == LMPX_IO_CAP_RES || ext == LMPX_POWER_RES ||
	    ext == LMPX_PING_RES)
		return;			/* answers to requests we never send */
	not_accepted_ext(LMP_ESCAPE4, ext, tid, ext <= LMPX_LAST ? ERR_UNSUPPORTED : ERR_UNKNOWN_LMP);
}

#if CTRL_HCI
/* ---- the host side (M5.2, main context) ---------------------------------------------------- */

static void tx_kick_main(void)
{
	uint32_t s = crit_enter();

	tx_kick();
	crit_exit(s);
}

static uint32_t link_ok(void)
{
	return c && c->state == CTRL_CL_UP && c->hci_up && !c->det_q;
}

static uint32_t is_peer(const uint8_t a[6])
{
	return c && c->state == CTRL_CL_UP && !memcmp(a, cs.peer, 6);
}

/* a request of ours waits for its answer for at most the LMP response
 * timeout */
static void lmp_wait(void)
{
	c->lmp_to = ms_now() + LMP_TO_MS;
}

static void lmp_done(void)
{
	if (!c->claim_want && !c->verify_wait && !c->feat_wait && c->featx_wait < 0 &&
	    c->enc_proc == ENC_NONE && c->sp == SP_NONE && (!c->pager || c->ms == MS_DONE))
		c->lmp_to = 0;
}

/* one Link Key Request for whichever challenge waits */
static void ask_key(void)
{
	if (c->key_req)
		return;
	c->key_req = 1;
	ctrl_hci_cl_key_req(cs.peer);
}

#if CTRL_KEY_MISSING
/* the master's challenge, our host has no key (Core spec Vol 2 Part C
 * 4.2.1.2): LMP_not_accepted 0x06 with its TID, the link stays */
static void claim_no_key(void)
{
	c->claim_want = 0;
	lmp_done();
	not_accepted(LMP_AU_RAND, c->claim_tid, ERR_KEY_MISSING);
}
#endif

static void auth_done(uint32_t status)
{
	c->verify_want = c->verify_wait = 0;
	lmp_done();
	log_bare("@@OWNCL auth t=%lu status=%02lx", UL(ms_now()), UL(status));
	ctrl_hci_cl_auth(status);
}

/* our challenge with new_key: the host's Authentication Requested with its
 * key (host 1, our TID), or our half of the mutual authentication after a
 * pairing (the pairing's TID; host: whether the host waits for it) */
static void verify_start(uint32_t tid, uint32_t host)
{
	uint8_t r[16];

	c->verify_want = 0;
	ctrl_hci_rand(r, 16);
	memcpy(c->ver_key, c->new_key, 16);
	cr_e1(c->ver_key, r, cs.peer, c->ver_sres, c->ver_aco);
	c->verify_wait = 1;
	c->verify_host = (uint8_t)host;
	lmp_wait();
	lmp_send(LMP_AU_RAND, tid, r, 16);
}

/* our challenge answered (0, or 0x05 for a wrong SRES), refused or timed
 * out. For the host: Authentication Complete, after our own pairing only
 * once the peer's half of the mutual authentication is through (or after
 * AUTH_HOLD_MS), so the host's encryption request never crosses the peer's
 * challenge. Our challenge back after a pairing the peer started: a wrong
 * SRES ends the link with 0x05 (Core spec Vol 2 Part C 4.2.1: the verifier
 * may detach), else nothing to the host */
static void verify_end(uint32_t status)
{
	if (c->verify_host && !status && c->sp_fresh) {
		c->verify_wait = 0;
		c->auth_hold = 1;
		c->hold_ms = ms_now() + AUTH_HOLD_MS;
		lmp_done();
		return;
	}
	if (c->verify_host) {
		auth_done(status);
		return;
	}
	c->verify_want = c->verify_wait = 0;
	lmp_done();
	log_bare("@@OWNCL auth t=%lu status=%02lx host=0", UL(ms_now()), UL(status));
	if (status == ERR_AUTH_FAIL)
		detach(ERR_AUTH_FAIL, WHY_LOCAL);
}

/* the end of an encryption procedure that did not change the state (as
 * master the context back as it was: receive off before a start, both
 * directions on before a stop) */
static void enc_fail(uint32_t reason)
{
	if (c->master && c->enc_proc == ENC_W_START)
		WR16(CRYPTO, 0x0000);
	else if (c->master && c->enc_proc == ENC_W_STOP && c->enc)
		WR16(CRYPTO, 0x0003);
	c->enc_proc = ENC_NONE;
	c->acl_pause = 0;
	lmp_done();
	log_bare("@@OWNCL enc t=%lu status=%02lx on=%lu", UL(ms_now()), UL(reason), UL(c->enc));
	if (c->enc_host)
		ctrl_hci_cl_enc(reason, c->enc);
	c->enc_host = 0;
	tx_kick_main();
}

/* LMP_start_encryption_req (Core spec Vol 2 Part C 4.2.5.3): Kc = E3(link
 * key, EN_RAND, COF = the ACO of the last authentication), reduced to the
 * agreed size (Part H 4.5), into the crypto context of the classic slot as
 * BBLib2 writes it (m5-classic-trace.md 18): control 0, Kc' least significant
 * byte first by bytes, control as it was, then transmit (bit 1) and receive
 * (bit 0) on, as a slave sets both before its LMP_accepted */
static void enc_start(const uint8_t en_rand[16])
{
	uint8_t kc[16], kcl[16];
	uint32_t i, v;

	cr_e3(c->key, en_rand, c->aco, kc);
	cr_reduce(kc, c->key_size, kcl);
	v = RD16(CRYPTO);
	WR16(CRYPTO, 0);
	for (i = 0; i < 16; i++)
		WR8(CRYPTO + 4U + i, kcl[i]);
	WR16(CRYPTO, v);
	WR16(CRYPTO, v | 0x0002U);
	WR16(CRYPTO, v | 0x0003U);
	memset(kc, 0, sizeof(kc));
	memset(kcl, 0, sizeof(kcl));
	accepted(LMP_START_ENC_REQ, c->enc_tid);
	c->enc = 1;
	c->enc_proc = ENC_NONE;
	c->acl_pause = 0;
	c->enc_host = 0;
	lmp_done();
	log_bare("@@OWNCL enc t=%lu status=00 on=1 size=%lu", UL(ms_now()), UL(c->key_size));
	ctrl_hci_cl_enc(0, 1);
	tx_kick_main();
}

/* LMP_stop_encryption_req: transmit off, then receive off (trace 17.5) */
static void enc_stop(void)
{
	WR16(CRYPTO, 0x0001);
	WR16(CRYPTO, 0x0000);
	accepted(LMP_STOP_ENC_REQ, c->enc_tid);
	c->enc = 0;
	c->enc_proc = ENC_NONE;
	c->acl_pause = 0;
	c->enc_host = 0;
	lmp_done();
	log_bare("@@OWNCL enc t=%lu status=00 on=0", UL(ms_now()));
	ctrl_hci_cl_enc(0, 0);
	tx_kick_main();
}

/* M5.4, encryption as master (Core spec Vol 2 Part C 4.2.5; m5-classic-trace.md
 * 34.6): the key size and start requests are always the master's, with the
 * TID of the mode request (ours or the slave's) */

/* the context's key Kc' = E3(link key, EN_RAND, ACO) reduced, in 34.6's
 * order: control 0, Kc' least significant byte first by bytes, control as
 * it was, transmit off, receive on (0x0001) before LMP_start_encryption_req */
static void m_start(void)
{
	uint8_t r[16], kc[16], kcl[16];
	uint32_t i, v;

	ctrl_hci_rand(r, 16);
	cr_e3(c->key, r, c->aco, kc);
	cr_reduce(kc, c->key_size, kcl);
	v = RD16(CRYPTO);
	WR16(CRYPTO, 0);
	for (i = 0; i < 16; i++)
		WR8(CRYPTO + 4U + i, kcl[i]);
	WR16(CRYPTO, v);
	WR16(CRYPTO, v & ~0x0002U);
	WR16(CRYPTO, (v & ~0x0002U) | 0x0001U);
	memset(kc, 0, sizeof(kc));
	memset(kcl, 0, sizeof(kcl));
	c->enc_proc = ENC_W_START;
	lmp_wait();
	lmp_send(LMP_START_ENC_REQ, c->enc_tid, r, 16);
}

/* the mode is agreed: our key size request (16) or, to stop, receive plain
 * and still transmit encrypted (control 0x0002, Core spec Vol 2 Part C
 * 4.2.5.4 step 1) and LMP_stop_encryption_req */
static void m_next(void)
{
	uint8_t m = CTRL_CL_KEY_MAX;

	lmp_wait();
	if (c->enc_proc == ENC_W_SIZE) {
		lmp_send(LMP_ENC_KEY_SIZE_REQ, c->enc_tid, &m, 1);
	} else {
		WR16(CRYPTO, 0x0002);
		lmp_send(LMP_STOP_ENC_REQ, c->enc_tid, &m, 0);
	}
}

/* the slave accepted our start (transmit on: 0x0003) or our stop (0) */
static void m_done(uint32_t on)
{
	WR16(CRYPTO, on ? 0x0003U : 0x0000U);
	c->enc = (uint8_t)on;
	c->enc_proc = ENC_NONE;
	c->acl_pause = 0;
	c->enc_host = 0;
	lmp_done();
	log_bare("@@OWNCL enc t=%lu status=00 on=%lu size=%lu role=master", UL(ms_now()), UL(on),
		 UL(c->key_size));
	ctrl_hci_cl_enc(0, on);
	tx_kick_main();
}

/* the peer's LMP_encryption_mode_req */
static void enc_mode_req(uint32_t mode, uint32_t tid)
{
	if (mode == 2U)
		mode = 1;		/* the Core spec: treat 2 as 1 */
	if (mode > 1U) {
		not_accepted(LMP_ENC_MODE_REQ, tid, ERR_ENC_MODE);
		return;
	}
	if (c->master && c->enc_proc == ENC_W_MODE) {
		not_accepted(LMP_ENC_MODE_REQ, tid, ERR_COLLISION);	/* the master's goes on */
		return;
	}
	if ((c->enc_proc != ENC_NONE && c->enc_proc != ENC_W_MODE) || c->sp != SP_NONE) {
		not_accepted(LMP_ENC_MODE_REQ, tid, ERR_NOT_ALLOWED);	/* or during a pairing */
		return;
	}
	/* on: needs an authentication done or running (its key and ACO); off:
	 * only while encrypted */
	if (mode ? c->enc || (!c->have_aco && !c->claim_want && !c->verify_want && !c->verify_wait) :
		   !c->enc) {
		not_accepted(LMP_ENC_MODE_REQ, tid, ERR_NOT_ALLOWED);
		return;
	}
	/* a mode request of ours crossing the master's: the master's goes on
	 * (it refuses ours with 0x23, which then finds no procedure of ours) */
	c->enc_proc = mode ? ENC_W_SIZE : ENC_W_STOP;
	c->enc_tid = (uint8_t)tid;
	c->enc_want = (uint8_t)mode;
	c->acl_pause = 1;
	lmp_wait();
	accepted(LMP_ENC_MODE_REQ, tid);
	if (c->master)
		m_next();		/* the master goes on (4.2.5.2) */
}

/* LMP_encryption_key_size_req (4.2.5.2): 7..16 accepted, above 16 our own
 * 16, below 7 refused with 0x20 (no encryption). As master it is the
 * slave's counter proposal to our 16: 7..16 accepted and the start follows,
 * else 0x20 */
static void enc_size_req(uint32_t size, uint32_t tid)
{
	uint8_t m = CTRL_CL_KEY_MAX;

	if (c->enc_proc != ENC_W_SIZE) {
		not_accepted(LMP_ENC_KEY_SIZE_REQ, tid, ERR_NOT_ALLOWED);
		return;
	}
	if (c->master) {
		if (size < CTRL_CL_KEY_MIN || size > CTRL_CL_KEY_MAX) {
			not_accepted(LMP_ENC_KEY_SIZE_REQ, tid, ERR_PARAM_VALUE);
			enc_fail(ERR_PARAM_VALUE);
			return;
		}
		accepted(LMP_ENC_KEY_SIZE_REQ, tid);
		c->key_size = (uint8_t)size;
		m_start();
		return;
	}
	if (size > CTRL_CL_KEY_MAX) {
		lmp_send(LMP_ENC_KEY_SIZE_REQ, c->enc_tid, &m, 1);
		return;
	}
	if (size < CTRL_CL_KEY_MIN) {
		not_accepted(LMP_ENC_KEY_SIZE_REQ, tid, ERR_PARAM_VALUE);
		enc_fail(ERR_PARAM_VALUE);
		return;
	}
	c->key_size = (uint8_t)size;
	c->enc_proc = ENC_W_START;
	accepted(LMP_ENC_KEY_SIZE_REQ, tid);
}

/* ---- Secure Simple Pairing (M5.3, main context) -------------------------------------------- */

static void rev(uint8_t *d, const uint8_t *s, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++)
		d[i] = s[n - 1U - i];
}

/* a public key between LMP's order (X, then Y, each least significant byte
 * first: Part C 5.3) and ctrl_crypto.h's (each most significant byte first) */
static void pk_turn(uint8_t *d, const uint8_t *s)
{
	rev(d, s, 24);
	rev(d + 24, s + 24, 24);
}

/* a nonce, commitment or check value of ours to the peer, least
 * significant byte first on the air (Part C 5.2) */
static void sp_send16(uint32_t op, const uint8_t v[16])
{
	uint8_t p[16];

	rev(p, v, 16);
	lmp_send(op, c->sp_tid, p, 16);
}

/* the f3 inputs of one side (own: ours): IOcap (authentication
 * requirements, OOB, IO capability from the top octet down, Part H 7.7.4)
 * and the BD_ADDR as an integer */
static void sp_side(uint32_t own, uint8_t io[3], uint8_t a[6])
{
	const uint8_t *s = own ? c->sp_io : c->sp_rio;

	io[0] = s[2];
	io[1] = s[1];
	io[2] = s[0];
	rev(a, own ? bd : cs.peer, 6);
}

/* E = f3(DHKey, N_self, N_other, 0, IOcap_self, A_self, A_other): Ea of the
 * initiator, Eb of the responder (Part H 7.7.4; R is 0 for Numeric
 * Comparison) */
static void sp_check_value(uint32_t own, uint8_t e[16])
{
	uint8_t io[3], x[3], a1[6], a2[6], r[16];

	memset(r, 0, sizeof(r));
	sp_side(own, io, a1);
	sp_side(!own, x, a2);
	cr_f3(c->dh, own ? c->n_own : c->n_peer, own ? c->n_peer : c->n_own, r, io, a1, a2, e);
}

/* the end of a pairing (0: both DHKey checks passed): Simple Pairing
 * Complete; a failure also ends a host's authentication waiting for it */
static void sp_end(uint32_t status)
{
	uint32_t host = c->sp_host;

	log_bare("@@OWNCL ssp t=%lu end status=%02lx role=%s", UL(ms_now()), UL(status),
		 c->sp_init ? "initiator" : "responder");
	c->sp = SP_NONE;
	c->sp_host = 0;
	memset(c->dh, 0, sizeof(c->dh));
	lmp_done();
	ctrl_hci_cl_sp_done(status, cs.peer);
	if (status && host)
		auth_done(status);
}

/* a pairing PDU out of its place: refused (0x24), and a pairing under way
 * ends (0x05) */
static void sp_refuse(uint32_t op, uint32_t tid)
{
	not_accepted(op, tid, ERR_NOT_ALLOWED);
	if (c->sp != SP_NONE)
		sp_end(ERR_AUTH_FAIL);
}

/* a pairing starts: with the host's IO capability reply next */
static void sp_begin(uint32_t init, uint32_t tid)
{
	c->sp = SP_IO_HOST;
	c->sp_init = (uint8_t)init;
	c->sp_tid = (uint8_t)tid;
	c->sp_tx = c->sp_acc = c->sp_rx = c->sp_dh = c->sp_conf = c->sp_f = 0;
	c->sp_fresh = c->sp_back = c->back_host = 0;
	ctrl_hci_rand(c->n_own, 16);
	lmp_wait();
	log_bare("@@OWNCL ssp t=%lu start role=%s tid=%lu key=%s", UL(ms_now()),
		 init ? "initiator" : "responder", UL(tid), c->kp.ok && !c->kp.used ? "ready" : "due");
}

/* pairing as initiator (the host's authentication without a key): the
 * host's Simple Pairing mode, the peer's SSP bits (controller: page 0 bit
 * 51; host: page 1 bit 0, tried when page 1 is not known), no encryption
 * (a new key under E0 is not ours) */
static uint32_t sp_possible(void)
{
	return c->cfg.ssp && c->have_rf && (c->rf[6] & 0x08U) && (!c->have_rf1 || (c->rf1[0] & 1U)) &&
	       !c->enc && c->enc_proc == ENC_NONE && c->sp == SP_NONE && !c->det_q;
}

/* our next public key PDU: the encapsulated header (major type 1, minor
 * type 1: the P-192 public key, 48 bytes; Part C 5.3), then its three
 * payloads, each after the last was accepted (4.2.7.2) */
static void sp_pk_next(void)
{
	uint8_t p[48];

	if (!c->sp_tx) {
		p[0] = 1;
		p[1] = 1;
		p[2] = 48;
		lmp_send(LMP_ENCAPS_HEADER, c->sp_tid, p, 3);
	} else {
		pk_turn(p, c->kp.pub);
		lmp_send(LMP_ENCAPS_PAYLOAD, c->sp_tid, p + 16U * (c->sp_tx - 1U), 16);
	}
	c->sp_tx++;
	lmp_wait();
}

/* the next steps whose inputs are in: the peer's PDUs, the host's replies,
 * the main loop's key pair and DHKey (sp_work) */
static void sp_run(void)
{
	uint8_t v[16];

	if (c->sp == SP_KEYS) {
		/* our public key: the initiator's first, the responder's after the
		 * initiator's has come in (4.2.7.2) */
		if (!c->sp_tx && (c->sp_init || c->sp_rx == 48U)) {
			if (!c->kp.ok || c->kp.used)
				return;		/* the main loop makes a pair first */
			c->kp.used = 1;
			sp_pk_next();
		}
		if (c->sp_acc < SP_PK_PDUS || c->sp_rx < 48U)
			return;
		c->sp = SP_NONCES;
		lmp_wait();
		if (!c->sp_init) {
			/* the responder commits (4.2.7.3.1): Cb = f1(PKbx, PKax, Nb, 0) */
			cr_f1(c->kp.pub, c->pk_peer, c->n_own, 0, v);
			sp_send16(LMP_SP_CONFIRM, v);
		}
		return;
	}
	if (c->sp != SP_CHECK || !c->sp_conf || !c->sp_dh)
		return;			/* the host's confirmation, the DHKey */
	if (c->sp_init) {
		if (c->sp_f & SPF_E_SENT)
			return;
		/* Ea (4.2.7.4). Without a DHKey (the peer's key is off the curve) a
		 * random value: the responder refuses it, the pairing fails at the
		 * DHKey check */
		if (c->sp_dh == 1U)
			sp_check_value(1, v);
		else
			ctrl_hci_rand(v, 16);
		c->sp_f |= SPF_E_SENT;
		lmp_wait();
		sp_send16(LMP_DHKEY_CHECK, v);
		return;
	}
	if (!(c->sp_f & SPF_E_IN) || (c->sp_f & SPF_E_SENT))
		return;
	/* the initiator's Ea, held until our host confirmed and the DHKey is made */
	sp_check_value(0, v);
	if (c->sp_dh != 1U || memcmp(v, c->e_peer, 16)) {
		not_accepted(LMP_DHKEY_CHECK, c->sp_tid, ERR_AUTH_FAIL);
		sp_end(ERR_AUTH_FAIL);
		return;
	}
	accepted(LMP_DHKEY_CHECK, c->sp_tid);
	sp_check_value(1, v);
	c->sp_f |= SPF_E_SENT;
	lmp_wait();
	sp_send16(LMP_DHKEY_CHECK, v);	/* the initiator's LMP_accepted ends it */
}

/* the association model from the IO capabilities (Part C 4.2.7, the IO
 * capability mapping): Numeric Comparison and Just Works are ours; Out of
 * Band (OOB data present on either side) and Passkey Entry (a keyboard
 * only side and the other not without input and output) are not: the PDU
 * that ends them, else 0. Our host (NoInputNoOutput) only ever pairs Just
 * Works *(the MITM bits are not looked at: inferred, they choose between
 * these models only where we refuse anyway)* */
static uint32_t sp_unsupported(void)
{
	if (c->sp_io[1] || c->sp_rio[1])
		return LMPX_OOB_FAILED;
	if ((c->sp_io[0] == 2U && c->sp_rio[0] != 3U) || (c->sp_rio[0] == 2U && c->sp_io[0] != 3U))
		return LMPX_PASSKEY_FAILED;
	return 0;
}

/* the IO capabilities are exchanged: the public keys next */
static void sp_keys(void)
{
	uint8_t x = (uint8_t)sp_unsupported();

	if (x) {
		lmp_send(LMP_ESCAPE4, c->sp_tid, &x, 1);
		sp_end(ERR_AUTH_FAIL);
		return;
	}
	c->sp = SP_KEYS;
	lmp_wait();
	sp_run();
}

/* the nonces are exchanged (and as initiator the commitment checked): the
 * numeric value g(PKax, PKbx, Na, Nb) mod 10^6 to the host (Part H 7.7.2;
 * our host accepts it in pairing mode, Just Works) */
static void sp_user(void)
{
	uint32_t g = c->sp_init ? cr_g(c->kp.pub, c->pk_peer, c->n_own, c->n_peer) :
				  cr_g(c->pk_peer, c->kp.pub, c->n_peer, c->n_own);

	c->sp = SP_CHECK;
	lmp_wait();
	log_bare("@@OWNCL ssp t=%lu value=%06lu", UL(ms_now()), UL(g % 1000000U));
	ctrl_hci_cl_user_conf(cs.peer, g % 1000000U);
}

/* both DHKey checks passed (4.2.7.4, Part H 7.7.3): LK = f2(DHKey,
 * N_master, N_slave, "btlk", BD_ADDR_master, BD_ADDR_slave), we the slave
 * or (M5.4) the master; Simple Pairing Complete, Link Key Notification with
 * LK as HCI carries it, then the mutual authentication with LK: the initiator
 * challenges first (with its TID), the responder answers with LK without
 * asking the host and challenges back with the initiator's TID, as BBLib2
 * (m5-classic-trace.md 25.1, L26).
 *
 * The key type (HCI 7.7.24): 0x05, an authenticated P-192 key, only when
 * both sides can display and confirm (IO capability 1, Numeric Comparison
 * with the users); else 0x04, unauthenticated (Just Works, our host:
 * NoInputNoOutput). BBLib2 reported 0 (a legacy combination key), which
 * BTstack counts as security level 3 (MITM protected) and stores without
 * its bonding test; 0x04 is level 2, what our host asks for, stored because
 * both sides ask for general bonding (hci.c 4928..4961, host_ownhost) */
static void sp_success(void)
{
	uint8_t m[6], s[6], lk[16];
	uint32_t host = c->sp_host, type;

	rev(m, c->master ? bd : cs.peer, 6);
	rev(s, c->master ? cs.peer : bd, 6);
	cr_f2(c->dh, c->master ? c->n_own : c->n_peer, c->master ? c->n_peer : c->n_own, m, s, lk);
	rev(c->new_key, lk, 16);
	memset(lk, 0, sizeof(lk));
	type = c->sp_io[0] == 1U && c->sp_rio[0] == 1U ? 0x05U : 0x04U;
	c->sp_fresh = 1;
	sp_end(0);
	ctrl_hci_cl_key_note(cs.peer, c->new_key, type);
	if (c->sp_init) {
		verify_start(c->sp_tid, host);
	} else {
		c->sp_back = 1;
		c->back_host = (uint8_t)host;
	}
}

/* the pairing PDUs from the peer (1: taken) */
static uint32_t sp_pdu(uint32_t op, uint32_t tid, const uint8_t *b, uint32_t n)
{
	uint8_t v[48];

	switch (op) {
	case LMP_ENCAPS_HEADER:
		/* the peer's public key: the initiator's first, the responder's
		 * after ours went through */
		if (c->sp != SP_KEYS || (c->sp_f & SPF_HDR_IN) || (c->sp_init && c->sp_acc < SP_PK_PDUS)) {
			sp_refuse(op, tid);
		} else if (n < 4 || b[1] != 1U || b[2] != 1U || b[3] != 48U) {
			not_accepted(op, tid, ERR_PARAM_VALUE);	/* not a P-192 public key */
			sp_end(ERR_AUTH_FAIL);
		} else {
			c->sp_f |= SPF_HDR_IN;
			lmp_wait();
			accepted(op, tid);
		}
		return 1;
	case LMP_ENCAPS_PAYLOAD:
		if (c->sp != SP_KEYS || !(c->sp_f & SPF_HDR_IN) || c->sp_rx >= 48U || n < 17) {
			sp_refuse(op, tid);
			return 1;
		}
		memcpy(c->pk_peer + c->sp_rx, b + 1, 16);
		c->sp_rx = (uint8_t)(c->sp_rx + 16U);
		lmp_wait();
		accepted(op, tid);
		if (c->sp_rx == 48U) {
			/* not checked here: the DHKey (main loop) checks it is on the
			 * curve; off it, the pairing fails at the DHKey check */
			memcpy(v, c->pk_peer, 48);
			pk_turn(c->pk_peer, v);
			sp_run();
		}
		return 1;
	case LMP_SP_CONFIRM:
		/* the responder's commitment: our nonce Na answers it (4.2.7.3.1) */
		if (c->sp != SP_NONCES || !c->sp_init || (c->sp_f & SPF_C_IN) || n < 17) {
			sp_refuse(op, tid);
			return 1;
		}
		rev(c->c_peer, b + 1, 16);
		c->sp_f |= SPF_C_IN | SPF_N_SENT;
		lmp_wait();
		sp_send16(LMP_SP_NUMBER, c->n_own);
		return 1;
	case LMP_SP_NUMBER:
		if (c->sp != SP_NONCES || n < 17 ||
		    (c->sp_init ? !(c->sp_f & SPF_N_SENT) : !!(c->sp_f & SPF_N_SENT))) {
			sp_refuse(op, tid);
			return 1;
		}
		rev(c->n_peer, b + 1, 16);
		if (c->sp_init) {
			/* the commitment check: Cb = f1(PKbx, PKax, Nb, 0) */
			cr_f1(c->pk_peer, c->kp.pub, c->n_peer, 0, v);
			if (memcmp(v, c->c_peer, 16)) {
				not_accepted(op, tid, ERR_AUTH_FAIL);
				sp_end(ERR_AUTH_FAIL);
				return 1;
			}
			accepted(op, tid);
		} else {
			accepted(op, tid);
			c->sp_f |= SPF_N_SENT;
			sp_send16(LMP_SP_NUMBER, c->n_own);
		}
		sp_user();
		return 1;
	case LMP_DHKEY_CHECK:
		if (c->sp != SP_CHECK || n < 17 ||
		    (c->sp_init ? !(c->sp_f & SPF_E_SENT) : !!(c->sp_f & SPF_E_IN))) {
			sp_refuse(op, tid);
			return 1;
		}
		rev(c->e_peer, b + 1, 16);
		if (!c->sp_init) {
			c->sp_f |= SPF_E_IN;
			lmp_wait();
			sp_run();
			return 1;
		}
		/* the responder's Eb */
		sp_check_value(0, v);
		if (c->sp_dh != 1U || memcmp(v, c->e_peer, 16)) {
			not_accepted(op, tid, ERR_AUTH_FAIL);
			sp_end(ERR_AUTH_FAIL);
			return 1;
		}
		accepted(op, tid);
		sp_success();
		return 1;
	default:
		return 0;
	}
}

/* the peer accepted a pairing PDU of ours (1: taken) */
static uint32_t sp_accepted(uint32_t op)
{
	if (c->sp == SP_KEYS && (op == LMP_ENCAPS_HEADER || op == LMP_ENCAPS_PAYLOAD) &&
	    c->sp_acc < c->sp_tx) {
		c->sp_acc++;
		lmp_wait();
		if (c->sp_tx < SP_PK_PDUS)
			sp_pk_next();
		else
			sp_run();
		return 1;
	}
	if (op == LMP_DHKEY_CHECK && c->sp == SP_CHECK && !c->sp_init && (c->sp_f & SPF_E_SENT)) {
		sp_success();		/* the initiator took our Eb */
		return 1;
	}
	return op >= LMP_ENCAPS_HEADER && op <= LMP_DHKEY_CHECK;
}

/* the extended pairing PDUs (IO capabilities, the failure notes; 1: taken) */
static uint32_t sp_ext(uint32_t ext, uint32_t tid, const uint8_t *b, uint32_t n)
{
	if (ext == LMPX_IO_CAP_REQ && n >= 5) {
		if (c->sp_init && (c->sp == SP_IO_PEER || c->sp == SP_IO_HOST) && c->master) {
			/* both sides started and we are the master: ours goes on (Part C
			 * 2.5.1), the slave's is refused (0x23) */
			not_accepted_ext(LMP_ESCAPE4, ext, tid, ERR_COLLISION);
			return 1;
		}
		if (c->sp_init && (c->sp == SP_IO_PEER || c->sp == SP_IO_HOST)) {
			/* both sides started: the master's transaction goes on (Part C
			 * 2.5.1), it refuses ours (0x23); we become the responder, with
			 * the host's reply if we have it, else when it comes */
			c->sp_init = 0;
			c->sp_tid = (uint8_t)tid;
			memcpy(c->sp_rio, b + 2, 3);
			ctrl_hci_cl_io_rsp(cs.peer, b[2], b[3], b[4]);
			if (c->sp == SP_IO_PEER) {
				uint8_t p[4] = { LMPX_IO_CAP_RES, c->sp_io[0], c->sp_io[1], c->sp_io[2] };

				lmp_send(LMP_ESCAPE4, tid, p, 4);
				sp_keys();
			}
			return 1;
		}
		if (c->sp != SP_NONE || c->det_q) {
			not_accepted_ext(LMP_ESCAPE4, ext, tid, ERR_COLLISION);
			return 1;
		}
		if (c->enc || c->enc_proc != ENC_NONE) {
			/* no new key under E0 *(our choice: a phone pairs before it
			 * encrypts)* */
			not_accepted_ext(LMP_ESCAPE4, ext, tid, ERR_NOT_ALLOWED);
			return 1;
		}
		/* the peer starts Secure Simple Pairing: its IO capabilities to the
		 * host, then the host is asked for ours */
		sp_begin(0, tid);
		memcpy(c->sp_rio, b + 2, 3);
		ctrl_hci_cl_io_rsp(cs.peer, b[2], b[3], b[4]);
		ctrl_hci_cl_io_req(cs.peer);
		return 1;
	}
	if (ext == LMPX_IO_CAP_RES && n >= 5) {
		if (c->sp != SP_IO_PEER || !c->sp_init) {
			not_accepted_ext(LMP_ESCAPE4, ext, tid, ERR_NOT_ALLOWED);
			return 1;
		}
		memcpy(c->sp_rio, b + 2, 3);
		ctrl_hci_cl_io_rsp(cs.peer, b[2], b[3], b[4]);
		sp_keys();
		return 1;
	}
	if (ext == LMPX_NUM_FAILED || ext == LMPX_PASSKEY_FAILED || ext == LMPX_OOB_FAILED) {
		if (c->sp != SP_NONE)
			sp_end(ERR_AUTH_FAIL);	/* the peer's user said no, or its model failed */
		return 1;
	}
	if (ext == LMPX_KEYPRESS)
		return 1;
	if (ext == LMPX_NOT_ACCEPTED && n >= 5 && b[3] == LMPX_IO_CAP_REQ) {
		if (c->sp == SP_IO_PEER && c->sp_init)
			sp_end(b[4]);	/* the peer refused our pairing */
		return 1;		/* else: ours lost a collision (above) */
	}
	return 0;
}

/* the long elliptic curve work (m5-plan.md 2.4): in the main loop (the 10
 * ms pass), never in the handler, which keeps the link served meanwhile;
 * at most one P-192 operation per pass, each timed and reported. Our key
 * pair is made ahead, at the radio start and again once a pairing has used
 * it and LMP has been quiet for KP_QUIET_MS (after the authentication and
 * the encryption start that follow a pairing), so a pairing waits only for
 * its DHKey; a pairing that finds no fresh pair makes one first */
static void sp_work(void)
{
	uint64_t t0;
	uint32_t need, ok, tries;
	const char *why;

	need = c->state == CTRL_CL_UP && c->sp == SP_KEYS && !c->sp_tx && (c->sp_init || c->sp_rx == 48U);
	if (!need && c->state == CTRL_CL_UP && c->sp != SP_NONE && c->sp_rx == 48U && c->sp_tx &&
	    !c->sp_dh) {
		/* the DHKey: none for a key off the curve (cr_p192_dhkey checks it,
		 * m5-plan.md 2.4) or for our own key sent back to us */
		t0 = uptime_us();
		ok = memcmp(c->pk_peer, c->kp.pub, 48) && cr_p192_dhkey(c->pk_peer, c->kp.priv, c->dh);
		c->sp_dh = ok ? 1U : 2U;
		log_bare("@@OWNCL p192 t=%lu op=dhkey us=%lu ok=%lu", UL(ms_now()), UL(uptime_us() - t0),
			 UL(ok));
		sp_run();
		return;
	}
	if (c->kp.ok && !c->kp.used)
		return;
	if (!need && c->state == CTRL_CL_UP &&
	    (c->sp != SP_NONE || c->lmp_to || c->auth_hold || c->key_req || ms_now() - c->lmp_ms < KP_QUIET_MS))
		return;
	why = need ? "pairing" : c->kp.ok ? "next" : "start";
	t0 = uptime_us();
	for (tries = 1;; tries++) {
		ctrl_hci_rand(c->kp.priv, 24);
		ok = (uint32_t)cr_p192_public(c->kp.priv, c->kp.pub);
		if (ok || tries >= 8U)
			break;		/* else not in 1..n-1: drawn again */
	}
	c->kp.ok = (uint8_t)ok;
	c->kp.used = 0;
	log_bare("@@OWNCL p192 t=%lu op=keypair us=%lu ok=%lu tries=%lu why=%s", UL(ms_now()),
		 UL(uptime_us() - t0), UL(ok), UL(tries), why);
	if (need)
		sp_run();
}

/* our feature pages (page 1: the host's bits, Vol 2 Part C 3.3) */
static void feat_page(uint32_t page, uint8_t f[8])
{
	memset(f, 0, 8);
	if (page == 0)
		memcpy(f, feat0, 8);
	else if (page == 1)
		f[0] = (uint8_t)(c->cfg.ssp | c->cfg.le << 1 | c->cfg.simul << 2);
}

/* ---- the role switch, the link manager's side (M5.4, main context; the header) ------------ */

/* the slave's LMP_switch_req (Core spec Vol 2 Part C 4.4.2): its instant in
 * slots of our clock (CLK27..1), even */
static void sw_req(const uint8_t *b, uint32_t n, uint32_t tid)
{
	uint32_t r = 0, inst = 0, now = 0, d = 0, s;

	if (!c->master || c->sw != SW_NONE)
		r = ERR_ROLE;		/* as slave we never become master; one at a time */
	else if (c->setup_done ? !(c->cfg.policy & 1U) : !c->allow_rs)
		r = ERR_ROLE;		/* the setup: Create Connection's flag; then the policy */
	else if (c->enc || c->enc_proc != ENC_NONE || c->sp != SP_NONE)
		r = ERR_NOT_ALLOWED;	/* E0 on or about to change (no encryption pause) */
	else if (n < 5 || !ctrl_clock(&now))
		r = ERR_INVALID;
	if (!r) {
		inst = ((u16le(b + 1) | u16le(b + 3) << 16) >> 1) & CTRL_CLK_MASK;
		d = (inst - now) & CTRL_CLK_MASK;
		if (d < CL_SW_MIN || d > 0x3FFFU)
			r = ERR_INSTANT;	/* passed, too close to arm for, or beyond timer 3 */
	}
	log_bare("@@OWNCL switch t=%lu req tid=%lu instant=%07lx ahead=%lu status=%02lx", UL(ms_now()),
		 UL(tid), UL(inst), UL(d), UL(r));
	if (r) {
		not_accepted(LMP_SWITCH_REQ, tid, r);
		return;
	}
	accepted(LMP_SWITCH_REQ, tid);
	s = crit_enter();
	(void)ctrl_clock(&now);
	c->sw = SW_WAIT;
	c->sw_hw = c->sw_fhs = c->sw_taken = 0;
	c->sw_inst = inst;
	c->sw_n = ctrl_ring_count_at(inst);
	WR16(EB_TIMER3, 2U * ((inst - now - CL_SW_ARM) & CTRL_CLK_MASK));
	WR16(BB_EN_TIMER, RD16(BB_EN_TIMER) | TIMER3);
	ctrl_ring_cl_now();		/* the link in every count around the instant */
	crit_exit(s);
}

/* the end of a switch (sw_done or sw_fail in the handler): the commands the
 * handler must not write, Role Change, ACL again. Before the received LMP
 * of the pass, so Role Change comes before a Connection Complete it
 * precedes */
static void sw_work(void)
{
	uint32_t s, st, ok = 1;
	uint8_t m = 5;

	s = crit_enter();
	st = c->state == CTRL_CL_UP ? c->sw : SW_NONE;
	crit_exit(s);
	if (st != SW_DONE && st != SW_FAIL)
		return;
	if (st == SW_DONE) {
		/* the old piconet: its entry reset, its clock event off (43.4) */
		ok = ctrl_cmd_write(0x6080U | PM << 5);
		WR16(BB_EN_PICO + 2U * PM, 0);
	} else if (c->sw_hw) {
		/* the master's entry as at the page response, piconet 1 released */
		ok = ctrl_cmd_write(0x6080U | PM << 5);
		s = crit_enter();
		WR16(CLKM(0), 0);
		WR16(CLKM(2), 0);
		WR16(CLKM(4), 0x000A);
		WR16(CLKM(0x1C), c->sw_old1c);
		crit_exit(s);
		ok &= ctrl_cmd_write(0x6080U | P << 5);
		WR16(EN_PICO, 0);
	}
	s = crit_enter();
	c->sw = SW_NONE;
	crit_exit(s);
	if (!ok)
		log_bare("@@OWNCL switch t=%lu cmd=failed", UL(ms_now()));
	if (st == SW_DONE) {
		ctrl_hci_cl_role(0, cs.peer, 1);
		if (c->setup_done)	/* (else setup_check sends it) */
			lmp_send(LMP_MAX_SLOT, OWN_TID, &m, 1);
	}
	tx_kick_main();
}

/* ---- the pager's LMP setup (M5.4, main context) ---------------------------------------------- */

/* the request of the setup step c->ms, our TID (we start each; 1 once a
 * role switch made us slave): features, version, features page 1 (when the
 * slave has extended features), the host connection; each after the answer
 * to the one before (m5-classic-trace.md 33.1, 42) */
static void ms_send(void)
{
	uint8_t r[11];

	if (c->ms == MS_FEATX && !(c->rf[7] & 0x80U))
		c->ms = MS_HOST;
	lmp_wait();
	if (c->ms == MS_FEAT) {
		lmp_send(LMP_FEATURES_REQ, OWN_TID, feat0, 8);
	} else if (c->ms == MS_VER) {
		r[0] = CTRL_LL_VERSION;
		r[1] = CTRL_LL_COMPANY & 0xFFU;
		r[2] = CTRL_LL_COMPANY >> 8;
		r[3] = CTRL_LL_SUBVER & 0xFFU;
		r[4] = CTRL_LL_SUBVER >> 8;
		lmp_send(LMP_VERSION_REQ, OWN_TID, r, 5);
	} else if (c->ms == MS_FEATX) {
		r[0] = LMPX_FEATURES_REQ;
		r[1] = 1;
		r[2] = 1;
		feat_page(1, r + 3);
		lmp_send(LMP_ESCAPE4, OWN_TID, r, 11);
	} else {
		lmp_send(LMP_HOST_CONN_REQ, OWN_TID, r, 0);
	}
}

/* the answer (or a refusal) to the request of setup step `step` */
static void ms_answer(uint32_t step)
{
	if (!c->pager || c->ms != step)
		return;
	c->ms++;
	ms_send();
}

/* no link for the host after all (the slave refused the host connection, or
 * the LMP response timeout): Connection Complete with the reason, our
 * LMP_detach */
static void ms_fail(uint32_t reason)
{
	c->ms = MS_DONE;
	c->rejected = 1;
	lmp_done();
	log_bare("@@OWNCL page t=%lu setup status=%02lx", UL(ms_now()), UL(reason));
	ctrl_hci_cl_conn_done(reason, cs.peer);
	detach(ERR_REMOTE_USER, WHY_LOCAL);
}

/* the slave's answer to our LMP_host_connection_req (reason 0: accepted):
 * our LMP_setup_complete (as slave after a switch the phone made in the
 * setup: TID 1), Connection Complete when the peer's is in */
static void ms_host(uint32_t reason)
{
	uint8_t z = 0;

	if (!c->pager || c->ms != MS_HOST)
		return;
	if (reason) {
		ms_fail(reason);
		return;
	}
	c->ms = MS_SETUP;
	lmp_send(LMP_SETUP_COMPLETE, OWN_TID, &z, 0);
	c->setup_tx = 1;
	setup_check();
}

/* the answers to requests of ours */
static void lmp_accepted(uint32_t op)
{
	if (sp_accepted(op))
		return;
	if (op == LMP_ENC_MODE_REQ && c->enc_proc == ENC_W_MODE) {
		c->enc_proc = c->enc_want ? ENC_W_SIZE : ENC_W_STOP;	/* the master goes on */
		if (c->master)
			m_next();
	} else if (op == LMP_ENC_KEY_SIZE_REQ && c->enc_proc == ENC_W_SIZE) {
		c->key_size = CTRL_CL_KEY_MAX;	/* our 16 accepted */
		if (c->master)
			m_start();
		else
			c->enc_proc = ENC_W_START;
	} else if (op == LMP_START_ENC_REQ && c->master && c->enc_proc == ENC_W_START) {
		m_done(1);
	} else if (op == LMP_STOP_ENC_REQ && c->master && c->enc_proc == ENC_W_STOP) {
		m_done(0);
	} else if (op == LMP_HOST_CONN_REQ) {
		ms_host(0);
	}
}

static void lmp_refused(uint32_t op, uint32_t reason)
{
	if (op == LMP_AU_RAND && c->verify_wait) {
		verify_end(reason);	/* e.g. 0x06: the master has no key */
	} else if (op >= LMP_ENCAPS_HEADER && op <= LMP_DHKEY_CHECK && c->sp != SP_NONE) {
		sp_end(reason);		/* the peer refused a pairing PDU of ours */
	} else if (op == LMP_FEATURES_REQ && c->feat_wait) {
		c->feat_wait = 0;
		lmp_done();
		ctrl_hci_cl_features(reason, -1, 0, c->rf);
	} else if ((op == LMP_ENC_MODE_REQ && c->enc_proc == ENC_W_MODE) ||
		   (op == LMP_ENC_KEY_SIZE_REQ && c->enc_proc == ENC_W_SIZE) ||
		   (c->master && op == LMP_START_ENC_REQ && c->enc_proc == ENC_W_START) ||
		   (c->master && op == LMP_STOP_ENC_REQ && c->enc_proc == ENC_W_STOP)) {
		enc_fail(reason);
	} else if (op == LMP_HOST_CONN_REQ) {
		ms_host(reason ? reason : 0x1FU);
	} else if (op == LMP_FEATURES_REQ || op == LMP_VERSION_REQ) {
		ms_answer(op == LMP_FEATURES_REQ ? MS_FEAT : MS_VER);
	}
}

/* the LMP PDUs the host changes (1: handled here) */
static uint32_t hci_lmp(uint32_t op, uint32_t tid, const uint8_t *b, uint32_t n)
{
	uint8_t r[16], aco[12];
	uint32_t ext, page;

	switch (op) {
	case LMP_FEATURES_REQ:
	case LMP_FEATURES_RES:
		if (n >= 9) {
			memcpy(c->rf, b + 1, 8);
			c->have_rf = 1;
		}
		if (op == LMP_FEATURES_REQ) {
			lmp_send(LMP_FEATURES_RES, tid, feat0, 8);
		} else if (c->feat_wait) {
			c->feat_wait = 0;
			lmp_done();
			ctrl_hci_cl_features(0, -1, 0, c->rf);
		} else {
			ms_answer(MS_FEAT);
		}
		return 1;
	case LMP_VERSION_RES:
		ms_answer(MS_VER);
		return 1;
	case LMP_HOST_CONN_REQ:
		if (c->pager || c->hci_req || c->setup_tx) {	/* (only the pager sends it) */
			not_accepted(op, tid, ERR_NOT_ALLOWED);
			return 1;
		}
		c->hci_req = 1;
		c->conn_tid = (uint8_t)tid;
		c->req_ms = ms_now();
		ctrl_hci_cl_conn_req(cs.peer, cs.cod);
		return 1;
	case LMP_AU_RAND:
		if (n < 17) {
			cs.lmp_bad++;
			return 1;
		}
		if (c->sp == SP_CHECK && !c->sp_init && (c->sp_f & SPF_E_SENT))
			sp_success();	/* the initiator took our Eb and goes on (its
					 * LMP_accepted taken as given) */
		if (c->enc_proc != ENC_NONE || c->sp != SP_NONE) {
			/* 4.2.5.1: no challenge during the procedure; nor during a pairing */
			not_accepted(op, tid, ERR_NOT_ALLOWED);
			return 1;
		}
		if (c->sp_fresh) {
			/* the mutual authentication after a pairing (4.2.7.4): the new
			 * key, the host is not asked; as responder our challenge back */
			c->sp_fresh = 0;
			cr_e1(c->new_key, b + 1, bd, r, aco);
			memcpy(c->key, c->new_key, 16);
			memcpy(c->aco, aco, 12);
			c->have_aco = 1;
			lmp_send(LMP_SRES, tid, r, 4);
			if (c->sp_back) {
				c->sp_back = 0;
				verify_start(c->sp_tid, c->back_host);
			}
			if (c->auth_hold) {
				c->auth_hold = 0;
				auth_done(0);
			}
			return 1;
		}
		c->claim_want = 1;
		c->claim_tid = (uint8_t)tid;
		memcpy(c->claim_rand, b + 1, 16);
		lmp_wait();
		ask_key();
		return 1;
	case LMP_SRES:
		if (!c->verify_wait || n < 5) {
			not_accepted(op, tid, ERR_NOT_ALLOWED);
			return 1;
		}
		if (!memcmp(b + 1, c->ver_sres, 4)) {
			memcpy(c->key, c->ver_key, 16);
			memcpy(c->aco, c->ver_aco, 12);
			c->have_aco = 1;
			verify_end(0);
		} else {
			verify_end(ERR_AUTH_FAIL);	/* for the host the link stays (HCI 7.1.15) */
		}
		return 1;
	case LMP_ACCEPTED:
		if (n >= 2)
			lmp_accepted(b[1]);
		return 1;
	case LMP_NOT_ACCEPTED:
		if (n >= 3)
			lmp_refused(b[1], b[2]);
		return 1;
	case LMP_ENC_MODE_REQ:
		enc_mode_req(n >= 2 ? b[1] : 0xFFU, tid);
		return 1;
	case LMP_ENC_KEY_SIZE_REQ:
		enc_size_req(n >= 2 ? b[1] : 0, tid);
		return 1;
	case LMP_START_ENC_REQ:
		if (c->master || c->enc_proc != ENC_W_START || n < 17) {	/* (only a master starts) */
			not_accepted(op, tid, ERR_NOT_ALLOWED);
		} else if (!c->have_aco) {	/* the authentication failed meanwhile */
			not_accepted(op, tid, ERR_NOT_ALLOWED);
			enc_fail(ERR_NOT_ALLOWED);
		} else {
			enc_start(b + 1);
		}
		return 1;
	case LMP_STOP_ENC_REQ:
		if (c->master || c->enc_proc != ENC_W_STOP)
			not_accepted(op, tid, ERR_NOT_ALLOWED);
		else
			enc_stop();
		return 1;
	case LMP_SWITCH_REQ:
		sw_req(b, n, tid);
		return 1;
	case LMP_MAX_SLOT_REQ:
		if (n >= 2 && b[1] >= 1 && b[1] <= 5)
			accepted(op, tid);	/* the RX buffer takes a DH5 */
		else
			not_accepted(op, tid, ERR_INVALID);
		return 1;
	case LMP_ENCAPS_HEADER:
	case LMP_ENCAPS_PAYLOAD:
	case LMP_SP_CONFIRM:
	case LMP_SP_NUMBER:
	case LMP_DHKEY_CHECK:
		return sp_pdu(op, tid, b, n);
	case LMP_ESCAPE4:
		break;
	default:
		return 0;
	}
	if (n < 2)
		return 0;
	ext = b[1];
	if (sp_ext(ext, tid, b, n))
		return 1;
	if (ext == LMPX_FEATURES_REQ && n >= 12) {
		page = b[2];
		if (page == 1) {
			memcpy(c->rf1, b + 4, 8);
			c->have_rf1 = 1;
		}
		c->rmax = b[3];
		r[0] = LMPX_FEATURES_RES;
		r[1] = (uint8_t)page;
		r[2] = 1;
		feat_page(page, r + 3);
		lmp_send(LMP_ESCAPE4, tid, r, 11);
		return 1;
	}
	if (ext == LMPX_FEATURES_RES && n >= 12) {
		if (b[2] == 1U) {	/* the peer's host bits (SSP: sp_possible) */
			memcpy(c->rf1, b + 4, 8);
			c->have_rf1 = 1;
		}
		if (c->featx_wait >= 0 && b[2] == (uint32_t)c->featx_wait) {
			c->featx_wait = -1;
			lmp_done();
			ctrl_hci_cl_features(0, b[2], b[3], b + 4);
		} else {
			ms_answer(MS_FEATX);
		}
		return 1;
	}
	if (ext == LMPX_NOT_ACCEPTED && n >= 5) {
		if (b[3] == LMPX_FEATURES_REQ && c->featx_wait >= 0) {
			page = (uint32_t)c->featx_wait;
			c->featx_wait = -1;
			lmp_done();
			memset(r, 0, 8);
			ctrl_hci_cl_features(b[4], (int32_t)page, 0, r);
		} else if (b[3] == LMPX_FEATURES_REQ) {
			ms_answer(MS_FEATX);
		}
		return 1;
	}
	return 0;
}

/* the host's answers and requests (HCI commands) */

uint32_t ctrl_cl_accept(const uint8_t a[6])
{
	const uint8_t z = 0;

	if (!is_peer(a) || c->pager || !c->hci_req || c->setup_tx || c->rejected)
		return ERR_UNKNOWN_CONN;
	/* as slave in every case: a host asking to become master gets a slave
	 * link (no role switch until M6) */
	accepted(LMP_HOST_CONN_REQ, c->conn_tid);
	lmp_send(LMP_SETUP_COMPLETE, 1, &z, 0);
	c->setup_tx = 1;
	setup_check();
	return 0;
}

uint32_t ctrl_cl_reject(const uint8_t a[6], uint32_t reason)
{
	if (!is_peer(a) || c->pager || !c->hci_req || c->setup_tx || c->rejected)
		return ERR_UNKNOWN_CONN;
	c->rejected = 1;
	c->rej_ms = ms_now();
	not_accepted(LMP_HOST_CONN_REQ, c->conn_tid, reason);
	ctrl_hci_cl_conn_done(reason, cs.peer);
	return 0;
}

uint32_t ctrl_cl_link_key(const uint8_t a[6], const uint8_t *key)
{
	uint8_t sres[4], aco[12];

	if (!is_peer(a))
		return ERR_UNKNOWN_CONN;
	if (!c->key_req)
		return ERR_DISALLOWED;
	c->key_req = 0;
	if (!key) {
		if (c->verify_want && !c->claim_want && sp_possible()) {
			/* the host has no key for its authentication: Secure Simple
			 * Pairing as the initiator, the host's IO capabilities first
			 * (Core spec Vol 2 Part F 4.2) */
			c->verify_want = 0;
			c->sp_host = 1;
			sp_begin(1, OWN_TID);
			ctrl_hci_cl_io_req(cs.peer);
		} else if (c->verify_want) {
			auth_done(ERR_PAIRING);	/* no pairing possible (or the guard below) */
		}
		if (c->claim_want) {
#if CTRL_KEY_MISSING
			claim_no_key();
			log_printf("own: classic: no link key from the host: LMP_not_accepted 0x06");
#else
			/* the bond safety guard: never LMP_not_accepted 0x06 (key
			 * missing), on which a phone may delete its bond */
			c->claim_want = 0;
			lmp_done();
			log_printf("own: classic: no link key from the host: link ended with LMP_detach 0x13 "
				   "(bond safety guard: never LMP_not_accepted 0x06)");
			detach(ERR_REMOTE_USER, WHY_GUARD);
#endif
		}
		return 0;
	}
	memcpy(c->new_key, key, 16);
	if (c->claim_want) {
		/* the master's challenge (4.2.1): SRES = E1(key, AU_RAND, our BD_ADDR) */
		cr_e1(key, c->claim_rand, bd, sres, aco);
		c->claim_want = 0;
		memcpy(c->key, key, 16);
		memcpy(c->aco, aco, 12);
		c->have_aco = 1;
		lmp_done();
		lmp_send(LMP_SRES, c->claim_tid, sres, 4);
	}
	if (c->verify_want)
		verify_start(OWN_TID, 1);
	return 0;
}

uint32_t ctrl_cl_auth(void)
{
	if (!link_ok())
		return ERR_UNKNOWN_CONN;
	/* a pairing the peer started (or its mutual authentication) answers the
	 * host's request with its result */
	if (c->sp != SP_NONE) {
		c->sp_host = 1;
		return 0;
	}
	if (c->sp_back) {
		c->back_host = 1;
		return 0;
	}
	if (c->verify_wait && !c->verify_host) {
		c->verify_host = 1;
		return 0;
	}
	if (c->verify_want || c->verify_wait || c->enc_proc != ENC_NONE || c->auth_hold)
		return ERR_DISALLOWED;
	c->sp_fresh = 0;		/* the peer never used it: the host's key from now on */
	c->verify_want = 1;
	ask_key();
	return 0;
}

uint32_t ctrl_cl_encrypt(uint32_t on)
{
	uint8_t m = (uint8_t)(on ? 1U : 0U);

	if (!link_ok())
		return ERR_UNKNOWN_CONN;
	if (c->enc_proc != ENC_NONE || c->verify_want || c->verify_wait || c->claim_want ||
	    c->sp != SP_NONE || c->auth_hold)
		return ERR_DISALLOWED;
	if (m == c->enc) {
		c->enc_now = 1;		/* nothing to change: Encryption Change at once */
		return 0;
	}
	if (m && !c->have_aco)
		return ERR_DISALLOWED;	/* no authentication on this link yet */
	c->enc_proc = ENC_W_MODE;
	c->enc_tid = (uint8_t)OWN_TID;
	c->enc_want = m;
	c->enc_host = 1;
	c->acl_pause = 1;
	lmp_wait();
	lmp_send(LMP_ENC_MODE_REQ, OWN_TID, &m, 1);
	return 0;
}

uint32_t ctrl_cl_features(int32_t page)
{
	uint8_t r[11];

	if (!link_ok())
		return ERR_UNKNOWN_CONN;
	if (page < 0) {
		if (c->have_rf) {
			c->feat_now = 1;
		} else if (!c->feat_wait) {
			c->feat_wait = 1;
			lmp_wait();
			lmp_send(LMP_FEATURES_REQ, OWN_TID, feat0, 8);
		}
		return 0;
	}
	if (page > 0xFF || c->featx_wait >= 0)
		return ERR_DISALLOWED;
	if (c->have_rf && !(c->rf[7] & 0x80U)) {
		c->featx_now = (uint8_t)(page + 1);	/* the peer has no extended features */
		return 0;
	}
	c->featx_wait = (int8_t)page;
	r[0] = LMPX_FEATURES_REQ;
	r[1] = (uint8_t)page;
	r[2] = 1;
	feat_page((uint32_t)page, r + 3);
	lmp_wait();
	lmp_send(LMP_ESCAPE4, OWN_TID, r, 11);
	return 0;
}

uint32_t ctrl_cl_key_size(uint32_t *size)
{
	if (!link_ok())
		return ERR_UNKNOWN_CONN;
	if (!c->enc)
		return 0x2FU;		/* Insufficient Security (HCI 7.5.7) */
	*size = c->key_size;
	return 0;
}

uint32_t ctrl_cl_io_reply(const uint8_t a[6], const uint8_t io[3], uint32_t reason)
{
	uint8_t p[4];

	if (!is_peer(a))
		return ERR_UNKNOWN_CONN;
	if (c->sp != SP_IO_HOST)
		return ERR_DISALLOWED;
	if (io && (io[0] > 3U || io[1] > 1U || io[2] > 5U))
		return ERR_INVALID_HCI;
	if (!io) {
		/* the host refuses (outside pairing mode): its reason to the phone
		 * (as initiator nothing went out yet) and in Simple Pairing
		 * Complete (Vol 4 Part E 7.1.36); 0 is no reason: 0x18 */
#if CTRL_KEY_MISSING
		if (!reason)
#else
		/* key missing (0x06) never (the bond safety guard) */
		if (!reason || reason == ERR_KEY_MISSING)
#endif
			reason = ERR_PAIRING;
		if (!c->sp_init)
			not_accepted_ext(LMP_ESCAPE4, LMPX_IO_CAP_REQ, c->sp_tid, reason);
		sp_end(reason);
		return 0;
	}
	memcpy(c->sp_io, io, 3);
	p[0] = c->sp_init ? LMPX_IO_CAP_REQ : LMPX_IO_CAP_RES;
	memcpy(p + 1, io, 3);
	lmp_send(LMP_ESCAPE4, c->sp_tid, p, 4);
	if (c->sp_init) {
		c->sp = SP_IO_PEER;
		lmp_wait();
	} else {
		sp_keys();
	}
	return 0;
}

uint32_t ctrl_cl_user_reply(const uint8_t a[6], uint32_t yes)
{
	uint8_t x = LMPX_NUM_FAILED;

	if (!is_peer(a))
		return ERR_UNKNOWN_CONN;
	if (c->sp != SP_CHECK || c->sp_conf)
		return ERR_DISALLOWED;
	if (!yes) {
		/* the user says no (4.2.7.3.1): the peer is told, the pairing fails */
		lmp_send(LMP_ESCAPE4, c->sp_tid, &x, 1);
		sp_end(ERR_AUTH_FAIL);
		return 0;
	}
	c->sp_conf = 1;
	lmp_wait();
	sp_run();
	return 0;
}

uint32_t ctrl_cl_disconnect(uint32_t reason)
{
	if (!c || c->state != CTRL_CL_UP || !c->hci_up)
		return ERR_UNKNOWN_CONN;
	if (c->det_q)
		return ERR_DISALLOWED;
	detach(reason, WHY_LOCAL);
	return 0;
}

uint32_t ctrl_cl_acl_put(const uint8_t *b, uint32_t n, uint32_t start)
{
	struct cl_frame *f;
	uint32_t s = crit_enter(), ok;

	ok = link_ok() && n && n <= FRAME_B && c->fq_w - c->fq_r < FRAME_N;
	if (ok) {
		f = &c->fq[c->fq_w % FRAME_N];
		memcpy(f->b, b, n);
		f->n = (uint16_t)n;
		f->at = 0;
		f->start = (uint8_t)(start != 0);
		c->fq_w++;
		tx_kick();
	}
	crit_exit(s);
	if (!ok)
		cs.frames_drop++;
	return ok;
}

const uint8_t *ctrl_cl_peer(void)
{
	return cs.peer;
}

/* ---- the host's settings -------------------------------------------------------------------- */

/* everything after the settings cleared: a new scan (and link) */
static void run_reset(void)
{
	const uint32_t at = (uint32_t)__builtin_offsetof(struct cl, state);

	memset((uint8_t *)c + at, 0, sizeof(*c) - at);
	c->flow = 1;
	c->sup_slots = SUP_DEFAULT;
	c->featx_wait = -1;
	c->t0_us = uptime_us();
}

static uint32_t scan_start(void)
{
	uint32_t s;

	ctrl_cl_lines();		/* the events of the run before */
	run_reset();
	c->disc = c->cfg.scan & 1U;
	c->page = (c->cfg.scan >> 1) & 1U;
	cs.runs++;
	cs.disc = c->disc;
	cs.sup_slots = SUP_DEFAULT;
	s = crit_enter();
	c->state = CTRL_CL_SCAN;
	crit_exit(s);
	ps.starts++;
	if ((!prep_done && !prep()) || !scan_setup(c->disc)) {
		s = crit_enter();
		c->en122 = 0;
		WR16(BB_EN_CL, 0);
		c->state = CTRL_CL_OFF;
		crit_exit(s);
		ps.fails++;
		log_printf("own: scans not started: a command write found the clock stopped");
		return 0x03;		/* Hardware Failure: a command write found the clock stopped */
	}
	s = crit_enter();
	c->t0 = ctrl_ring_count() + T0_LEAD;
	crit_exit(s);
	ctrl_ring_classic(1);
	return 0;
}

static void scan_off(void)
{
	uint32_t s = crit_enter();

	if (c->state == CTRL_CL_SCAN) {
		c->en122 = 0;
		WR16(BB_EN_CL, 0);
		c->state = CTRL_CL_OFF;
		ctrl_ring_classic(0);
	}
	crit_exit(s);
}

uint32_t ctrl_cl_open(const uint8_t a[6])
{
	struct cl *n;

	ctrl_cl_halt();
	n = mem_alloc(sizeof(*n));
	if (!n)
		return 0;
	memset(n, 0, sizeof(*n));
	n->state = CTRL_CL_OFF;
	n->featx_wait = -1;
	memcpy(bd, a, 6);
	memset(&cs, 0, sizeof(cs));
	prep_done = 0;			/* a new radio start: EBRAM was cleared */
	c = n;
	return 1;
}

uint32_t ctrl_cl_set_scan(uint32_t scan)
{
	if (!c)
		return ERR_DISALLOWED;
	c->cfg.scan = (uint8_t)(scan & 3U);
	if (c->state == CTRL_CL_UP || c->state == CTRL_CL_DONE || c->state == CTRL_CL_PAGE)
		return 0;		/* kept: the scans run again after the link or the page */
	scan_off();
	return c->cfg.scan ? scan_start() : 0;
}

uint32_t ctrl_cl_get_scan(void)
{
	return c ? c->cfg.scan : 0;
}

void ctrl_cl_heartbeat(void)
{
	static const char *const states[] = { "off", "scan", "up", "done", "page" };
	struct ctrl_stats r;
	struct ps_count p;
	uint32_t s, st, scan, page, en, now;

	if (!c)
		return;
	s = crit_enter();
	p = ps;
	st = c->state;
	scan = c->cfg.scan;
	page = c->page;
	en = c->en122;
	now = ctrl_ring_count();
	crit_exit(s);
	ctrl_get_stats(&r);
	/* counts of 1.25 ms; the ring asks a few counts ahead (negative) */
	log_printf("hb: own scans %s, enable %lu page %lu, events %04lx; page scan windows %lu cut %lu, "
		   "entries %lu taken %lu moved %lu, last %ld ms ago; fhs %lu refused %lu; starts %lu "
		   "failed %lu; ring late %lu, 0162 seen %04lx", st < 5U ? states[st] : "?", UL(scan),
		   UL(page), UL(en), UL(p.win), UL(p.cut), UL(p.ent), UL(p.taken), UL(p.moved),
		   (long)((int32_t)(now - p.n) / 4 * 5), UL(p.fhs), UL(p.refused), UL(p.starts),
		   UL(p.fails), UL(r.late), UL(r.st162));
}

void ctrl_cl_set_cod(uint32_t cod)
{
	if (!c)
		return;
	c->cfg.cod = cod & 0xFFFFFFU;
	if (prep_done) {		/* the hardware takes it at every FHS */
		WR16(EB_COD, COD & 0xFFFFU);
		WR16(EB_COD + 2U, COD >> 16);
	}
}

uint32_t ctrl_cl_get_cod(void)
{
	return c ? c->cfg.cod : 0;
}

void ctrl_cl_set_name(const uint8_t name[248])
{
	if (c)
		memcpy(c->cfg.name, name, 248);
}

const uint8_t *ctrl_cl_get_name(void)
{
	return c ? c->cfg.name : 0;
}

/* the EIR packet: the host's whole structures that fit a DH1 */
void ctrl_cl_set_eir(const uint8_t eir[240])
{
	uint32_t at = 0;

	if (!c)
		return;
	while (at < 240U && eir[at] && at + 1U + eir[at] <= PKT_MAX)
		at += 1U + eir[at];
	memcpy(c->cfg.eir, eir, at);
	c->cfg.eir_n = (uint8_t)at;
	if (c->state == CTRL_CL_SCAN && c->disc) {	/* in force at once */
		scan_off();
		(void)scan_start();
	}
}

void ctrl_cl_set_host_feat(uint32_t ssp, uint32_t le, uint32_t simul)
{
	if (!c)
		return;
	c->cfg.ssp = (uint8_t)(ssp != 0);
	c->cfg.le = (uint8_t)(le != 0);
	c->cfg.simul = (uint8_t)(simul != 0);
}

void ctrl_cl_set_policy(uint32_t policy)
{
	if (c)
		c->cfg.policy = (uint16_t)policy;
}

/* ---- our page (M5.4, main context) ---------------------------------------------------------- */

static uint32_t lap_of(const uint8_t *a)
{
	return (uint32_t)a[0] | (uint32_t)a[1] << 8 | (uint32_t)a[2] << 16;
}

/* the page train over without a link (status: Connection Complete's; tell
 * 0: HCI Reset, nothing to the host): the page response event off, the page
 * entries idle; the next pass runs the scans again (state DONE) */
static void page_end(uint32_t status, uint32_t tell)
{
	uint32_t s = crit_enter(), was = c->state == CTRL_CL_PAGE;

	if (was) {
		c->en122 = 0;
		WR16(BB_EN_CL, 0);
		c->state = CTRL_CL_DONE;
		ctrl_ring_classic(0);
	}
	crit_exit(s);
	if (!was)
		return;
	log_bare("@@OWNCL page t=%lu end status=%02lx", UL(ms_now()), UL(status));
	if (tell)
		ctrl_hci_cl_conn_done(status, c->pg_bd);
}

/* Create Connection (m5-classic-trace.md 34.1 in its order, 42): 0x4F0912
 * read first; clock entry 1 + 0x12 cleared, the scan events off, the EIR
 * slot and the classic slot released, the scans' piconet reset (0x60A0) and
 * its clock event off, our entry as piconet 0's access code, the classic
 * slot set up again (its context cleared), LT_ADDR 1, the paged device's
 * repetition mode in 0x4F0910 bits 2..3 and its entry at 0x4F12A8, the
 * clock offset estimate, clock entry 0 reset, the page response event; the
 * page entries from the next refill, 0x4F0912 bits 0..4, the page command
 * from the main loop (hci_poll) once the first page entry is in the ring */
uint32_t ctrl_cl_page(const uint8_t a[6], uint32_t psrm, uint32_t clkofs, uint32_t page_to,
		      uint32_t allow_rs)
{
	uint32_t s, st, v, sr;

	if (!c)
		return ERR_DISALLOWED;
	if (psrm > 2U)
		return ERR_INVALID_HCI;
	s = crit_enter();
	st = c->state;
	crit_exit(s);
	if (st == CTRL_CL_UP && !c->pager && !c->hci_up && !memcmp(a, cs.peer, 6)) {
		/* the phone's own page made a link with us a moment ago: a
		 * collision (0x0B, held after the Command Status); its link goes on */
		ctrl_hci_cl_conn_done(ERR_EXISTS, a);
		return 0;
	}
	if (st == CTRL_CL_UP || st == CTRL_CL_PAGE)
		return ERR_DISALLOWED;	/* one classic link, one page */
	ctrl_cl_lines();
	if (!prep_done && !prep())
		return ERR_HW;
	sr = RD16(BB_PAGE_SR);
	WR16(CLK(0x12), 0);
	s = crit_enter();
	if (c->en122 & CL_INQSCAN)
		WR16(BB_EN_CL, CL_INQSCAN);
	WR16(BB_EN_CL, 0);
	run_reset();			/* state OFF: the ring pads the classic counts */
	crit_exit(s);
	WR16(BB_EN_FIRST + 2U * KE, 0);
	WR16(BB_TX_FLAGS + 8U * KE, 1);
	WR16(BB_TX_FLAGS + 8U * KE + 2U, 1);
	WR16(BB_LINK_MASK, RD16(BB_LINK_MASK) & ~(1U << KE));
	WR16(EN_SLOT, 0);
	WR16(TXF(0), 1);
	WR16(TXF(1), 1);
	WR16(BB_LINK_MASK, RD16(BB_LINK_MASK) & ~(1U << K));
	if (!ctrl_cmd_write(0x6080U | P << 5))
		goto hw;
	WR16(EN_PICO, 0);
	put_entry(EB_SYNC_SLOT + 0xCU * PM, lap_of(bd), bd[3], (uint32_t)bd[4] | (uint32_t)bd[5] << 8);
	if (!slot_setup(K))
		goto hw;
	cs.lt = 1;			/* the one link: LT_ADDR 1 */
	v = RD16(BB_SCANMODE) & ~0x000CU;
	WR16(BB_SCANMODE, v);
	WR16(BB_SCANMODE, v | psrm << 2);
	put_entry(EB_SYNC_PAGED, lap_of(a), a[3], (uint32_t)a[4] | (uint32_t)a[5] << 8);
	WR16(BB_PAGE_CLKOFS, clkofs & 0x7FFFU);
	WR16(CLKM(0), 0);
	WR16(CLKM(0xE), 0);
	WR16(CLKM(2), 0);
	WR16(CLKM(4), 0x0014);
	s = crit_enter();
	c->master = c->pager = 1;
	c->allow_rs = (uint8_t)(allow_rs != 0);
	c->lp = PM;
	c->pg_cmd = 1;
	memcpy(c->pg_bd, a, 6);
	memcpy(cs.peer, a, 6);
	cs.cod = 0;			/* (the master gets no FHS) */
	c->pg_end_ms = ms_now() + (page_to * 5U + 7U) / 8U;
	c->en122 = CL_PAGE_RSP;
	WR16(BB_EN_CL, c->en122);
	c->state = CTRL_CL_PAGE;
	crit_exit(s);
	ctrl_ring_classic(1);
	WR16(BB_PAGE_SR, (sr & ~0x1FU) | (psrm == 1U ? 5U : psrm == 2U ? 6U : 0U));
	log_bare("@@OWNCL page t=%lu start psrm=%lu clkofs=%04lx timeout=%lu", UL(ms_now()), UL(psrm),
		 UL(clkofs), UL(page_to));
	return 0;
hw:
	s = crit_enter();
	c->state = CTRL_CL_DONE;	/* the next pass runs the scans again */
	crit_exit(s);
	return ERR_HW;
}

uint32_t ctrl_cl_page_cancel(const uint8_t *a)
{
	uint32_t s, st;

	if (!c)
		return ERR_UNKNOWN_CONN;
	s = crit_enter();
	st = c->state;
	crit_exit(s);
	if (st == CTRL_CL_PAGE && (!a || !memcmp(a, c->pg_bd, 6))) {
		page_end(ERR_UNKNOWN_CONN, a != 0);
		return 0;
	}
	if (!a || st != CTRL_CL_UP || memcmp(a, cs.peer, 6))
		return ERR_UNKNOWN_CONN;
	if (c->hci_up)
		return ERR_EXISTS;	/* Connection Complete went up already */
	if (!c->pager || c->rejected)
		return ERR_UNKNOWN_CONN;
	/* the paged device answered, Connection Complete not yet: the link is
	 * detached (Core spec Vol 4 Part E 7.1.7) */
	c->ms = MS_DONE;
	c->rejected = 1;
	lmp_done();
	ctrl_hci_cl_conn_done(ERR_UNKNOWN_CONN, a);
	detach(ERR_REMOTE_USER, WHY_LOCAL);
	return 0;
}

/* the 10 ms pass: answers due without LMP, the timeouts, the scans again
 * after a link or a page; M5.4: the page command, the page timeout, the
 * pager's LMP setup */
static void hci_poll(void)
{
	uint32_t s, now = ms_now(), done;
	uint8_t z[8];

	if (c->state == CTRL_CL_PAGE) {
		if (c->pg_cmd && c->pg_in) {
			/* the page command once the first page entries are in the ring
			 * (34.1 step 18): P << 11 | LT_ADDR << 8 */
			c->pg_cmd = 0;
			if (!ctrl_cmd_write(PM << 11 | (uint32_t)cs.lt << 8))
				page_end(ERR_HW, 1);
		}
		if ((int32_t)(now - c->pg_end_ms) >= 0)
			page_end(ERR_PAGE_TIMEOUT, 1);	/* nobody answered */
	}
	if (c->state == CTRL_CL_UP) {
		if (c->pager && c->ms == MS_START) {
			c->ms = MS_FEAT;	/* the page response: the pager's LMP setup */
			ms_send();
		}
		if (c->feat_now) {
			c->feat_now = 0;
			ctrl_hci_cl_features(0, -1, 0, c->rf);
		}
		if (c->featx_now) {
			memset(z, 0, sizeof(z));
			ctrl_hci_cl_features(ERR_UNSUPPORTED, c->featx_now - 1, 0, z);
			c->featx_now = 0;
		}
		if (c->enc_now) {
			c->enc_now = 0;
			ctrl_hci_cl_enc(0, c->enc);
		}
		if (c->hci_req && !c->setup_tx && !c->rejected && now - c->req_ms >= ACCEPT_TO_MS) {
			/* the host never answered: the Connection Accept Timeout */
			c->rejected = 1;
			c->rej_ms = now;
			not_accepted(LMP_HOST_CONN_REQ, c->conn_tid, ERR_ACCEPT_TO);
			ctrl_hci_cl_conn_done(ERR_ACCEPT_TO, cs.peer);
		}
		if (c->rejected && !c->det_q && now - c->rej_ms >= REJECT_TO_MS)
			detach(ERR_REMOTE_USER, WHY_LOCAL);	/* the master did not detach */
		if (c->auth_hold && (int32_t)(now - c->hold_ms) >= 0) {
			c->auth_hold = 0;	/* the peer did not challenge us back */
			auth_done(0);
		}
		if (c->lmp_to && (int32_t)(now - c->lmp_to) >= 0) {
			c->lmp_to = 0;	/* the LMP response timeout */
			if (c->pager && c->ms < MS_DONE)
				ms_fail(ERR_LMP_TIMEOUT);	/* the setup stalled */
			if (c->sp != SP_NONE)
				sp_end(ERR_LMP_TIMEOUT);	/* the pairing stalled (or the host) */
			if (c->verify_wait)
				verify_end(ERR_LMP_TIMEOUT);
			if (c->feat_wait) {
				c->feat_wait = 0;
				ctrl_hci_cl_features(ERR_LMP_TIMEOUT, -1, 0, c->rf);
			}
			if (c->featx_wait >= 0) {
				memset(z, 0, sizeof(z));
				ctrl_hci_cl_features(ERR_LMP_TIMEOUT, c->featx_wait, 0, z);
				c->featx_wait = -1;
			}
			if (c->enc_proc != ENC_NONE)
				enc_fail(ERR_LMP_TIMEOUT);
			if (c->claim_want) {	/* no key in time: as for a negative reply */
#if CTRL_KEY_MISSING
				c->key_req = 0;
				claim_no_key();
#else
				c->claim_want = 0;
				c->key_req = 0;
				detach(ERR_REMOTE_USER, WHY_GUARD);
#endif
			}
		}
	}
	s = crit_enter();
	done = c->state == CTRL_CL_DONE;
	crit_exit(s);
	if (!done)
		return;
	ctrl_cl_lines();
	if (c->cfg.scan) {
		(void)scan_start();
	} else {
		s = crit_enter();
		c->state = CTRL_CL_OFF;
		crit_exit(s);
	}
}
#endif

static void lmp_rx(const uint8_t *b, uint32_t n)
{
	static const uint8_t name[] = CTRL_CL_NAME;
	const uint8_t *nm = name;
	uint32_t op = b[0] >> 1, tid = b[0] & 1U, v, off, nl = sizeof(name) - 1U;
	uint8_t r[16];

	cs.lmp_rx++;
	lmp_line("rx", b, n);
#if CTRL_HCI
	c->lmp_ms = ms_now();
	if (hci_lmp(op, tid, b, n))
		return;
	if (c) {		/* the host's name (Write Local Name, up to 248 bytes) */
		nm = c->cfg.name;
		for (nl = 0; nl < 248U && nm[nl]; nl++)
			;
	}
#endif
	switch (op) {
	case LMP_NAME_REQ:
		off = n >= 2 ? b[1] : 0xFFU;
		if (nl ? off >= nl : off != 0U) {
			not_accepted(op, tid, ERR_INVALID);
			return;
		}
		memset(r, 0, sizeof(r));
		r[0] = (uint8_t)off;
		r[1] = (uint8_t)nl;
		v = nl - off;
		memcpy(r + 2, nm + off, v < 14U ? v : 14U);
		lmp_send(LMP_NAME_RES, tid, r, 16);
		return;
	case LMP_CLKOFFSET_REQ:
		if (MASTER()) {		/* only a master asks (Part C 4.3.1) */
			not_accepted(op, tid, ERR_NOT_ALLOWED);
			return;
		}
		v = clk_offset();
		r[0] = (uint8_t)v;
		r[1] = (uint8_t)(v >> 8);
		lmp_send(LMP_CLKOFFSET_RES, tid, r, 2);
		return;
	case LMP_DETACH:
		v = crit_enter();
		link_end(n >= 2 ? b[1] : 0, WHY_PEER);
		crit_exit(v);
		return;
	case LMP_AU_RAND:
		/* only without a host (hci_lmp takes it with one): no key */
#if CTRL_KEY_MISSING
		not_accepted(op, tid, ERR_KEY_MISSING);	/* Core spec Vol 2 Part C 4.2.1.2 */
#else
		/* the bond safety guard: never LMP_not_accepted 0x06 (key missing) */
		detach(ERR_REMOTE_USER, WHY_GUARD);
#endif
		return;
	case LMP_IN_RAND:
		not_accepted(op, tid, ERR_PAIRING);
		return;
	case LMP_COMB_KEY:
	case LMP_UNIT_KEY:
	case LMP_SRES:
	case LMP_TEMP_RAND:
	case LMP_TEMP_KEY:
	case LMP_SEMI_KEY:
		not_accepted(op, tid, ERR_NOT_ALLOWED);
		return;
	case LMP_VERSION_REQ:
		r[0] = CTRL_LL_VERSION;
		r[1] = CTRL_LL_COMPANY & 0xFFU;
		r[2] = CTRL_LL_COMPANY >> 8;
		r[3] = CTRL_LL_SUBVER & 0xFFU;
		r[4] = CTRL_LL_SUBVER >> 8;
		lmp_send(LMP_VERSION_RES, tid, r, 5);
		return;
	case LMP_FEATURES_REQ:
		lmp_send(LMP_FEATURES_RES, tid, feat0, 8);
		return;
	case LMP_QOS:
		if (n >= 3)
			cs.tpoll = u16le(b + 1);
		return;
	case LMP_QOS_REQ:
		if (n >= 3)
			cs.tpoll = u16le(b + 1);
		accepted(op, tid);
		return;
	case LMP_MAX_SLOT:
		cs.master_slot_max = n >= 2 ? b[1] : 0;
		return;
	case LMP_MAX_SLOT_REQ:
		if (n >= 2 && b[1] == 1)
			accepted(op, tid);
		else
			not_accepted(op, tid, ERR_UNSUPPORTED);	/* single slot packets only */
		return;
	case LMP_TIMING_REQ:
		r[0] = 250;			/* drift, ppm */
		r[1] = 10;			/* jitter, us */
		lmp_send(LMP_TIMING_RES, tid, r, 2);
		return;
	case LMP_SETUP_COMPLETE:
		c->setup_rx = 1;
		setup_check();
		return;
	case LMP_HOST_CONN_REQ:
		accepted(op, tid);
		c->hostconn = 1;
		if (!c->setup_tx) {
			lmp_send(LMP_SETUP_COMPLETE, 1, r, 0);
			c->setup_tx = 1;
		}
		setup_check();
		return;
	case LMP_SLOT_OFFSET:
		return;
	case LMP_SET_AFH:
		if (MASTER())
			break;		/* only a master sends it: 0x1A below, as before M6.2 */
		afh_take(b, n);
		return;
	case LMP_PAGE_MODE_REQ:
	case LMP_PAGE_SCAN_MODE_REQ:
		if (n >= 2 && b[1] == 0)
			accepted(op, tid);	/* the mandatory scheme */
		else
			not_accepted(op, tid, ERR_INVALID);
		return;
	case LMP_SUP_TIMEOUT:
		if (MASTER())
			return;		/* only a master sends it (Part C 4.1.6): ours stays */
		v = n >= 3 ? u16le(b + 1) : 0;
		cs.sup_slots = v;
		if (!v)
			v = SUP_DEFAULT;	/* 0 (none) keeps the default: the radio must stop */
		c->sup_slots = v;
		if (c->setup_done) {
			off = crit_enter();
			if (c->state == CTRL_CL_UP)
				set_limit(v >> 1);
			crit_exit(off);
		}
		log_bare("@@OWNCL supto t=%lu slots=%lu limit=%lu", UL(ms_now()), UL(cs.sup_slots),
			 UL(c->setup_done ? v >> 1 : c->limit));
		return;
	case LMP_ACCEPTED:
	case LMP_NOT_ACCEPTED:
	case LMP_CLKOFFSET_RES:
	case LMP_VERSION_RES:
	case LMP_FEATURES_RES:
	case LMP_TIMING_RES:
	case LMP_NAME_RES:
	case LMP_AUTO_RATE:
	case LMP_PREFERRED_RATE:
		return;			/* answers and notes that need nothing from us */
	case LMP_ESCAPE4:
		if (n < 2) {
			cs.lmp_bad++;
			return;
		}
		lmp_ext(b, n, tid);
		return;
	default:
		break;
	}
	not_accepted(op, tid, unsupported(op) ? ERR_UNSUPPORTED : ERR_UNKNOWN_LMP);
}

/* ---- the ACL side (main context) ---------------------------------------------------------- */

#if !CTRL_HCI
static void acl_rx(uint32_t llid, const uint8_t *b, uint32_t n)
{
	uint32_t want;

	if (llid == 2U) {
		if (c->ra_n)
			cs.ra_bad++;	/* the frame before never finished */
		c->ra_n = 0;
	} else if (!c->ra_n) {
		cs.ra_bad++;		/* a continuation without a start */
		return;
	}
	if (c->ra_n + n > CTRL_CL_FRAME) {
		cs.ra_bad++;
		c->ra_n = 0;
		return;
	}
	memcpy(c->ra + c->ra_n, b, n);
	c->ra_n += n;
	if (c->ra_n < 4)
		return;
	want = 4U + u16le(c->ra);
	if (want > CTRL_CL_FRAME) {
		cs.ra_bad++;
		c->ra_n = 0;
		return;
	}
	if (c->ra_n < want)
		return;
	if (c->ra_n > want)
		cs.ra_bad++;		/* bytes after the frame dropped */
	cs.frames_in++;
	c->ra_n = 0;
	ctrl_l2_frame(c->ra, want, ms_now());
}

uint32_t ctrl_cl_acl_put(const uint8_t *b, uint32_t n)
{
	struct cl_frame *f;
	uint32_t s = crit_enter(), ok;

	ok = c && c->state == CTRL_CL_UP && !c->det_q && n && n <= CTRL_CL_FRAME &&
	     c->fq_w - c->fq_r < FRAME_N;
	if (ok) {
		f = &c->fq[c->fq_w % FRAME_N];
		memcpy(f->b, b, n);
		f->n = (uint16_t)n;
		f->at = 0;
		c->fq_w++;
		tx_kick();
	}
	crit_exit(s);
	if (!ok)
		cs.frames_drop++;
	return ok;
}

uint32_t ctrl_cl_disconnect(void)
{
	if (!ctrl_cl_link_up())
		return 0;
	detach(ERR_REMOTE_USER, WHY_LOCAL);
	return 1;
}
#endif

/* ---- the main loop's poll ------------------------------------------------------------------- */

static void ev_line(const struct cl_ev *e)
{
	char addr[18];
#if !CTRL_HCI
	struct ctrl_l2_stats l;
#endif

	switch (e->kind) {
	case EV_UP:
		mac_text(addr, cs.peer);
		log_printf("own: classic link up with %s, LT_ADDR %lu, piconet %lu, class of device 0x%06lx%s",
			   addr, UL(cs.lt), UL(e->b ? PM : P), UL(cs.cod), e->b ? ", we are master" : "");
		log_bare("@@OWNCL up t=%lu peer=%s lt=%lu p=%lu sr=%lu psm=%lu cod=%06lx clk=%08lx "
			 "clkofs=%04lx flags=%04lx role=%s", UL(ms_of(e->us)), addr, UL(cs.lt),
			 UL(e->b ? PM : P), UL(cs.sr), UL(cs.psm), UL(cs.cod), UL(cs.mclk), UL(cs.clkofs),
			 UL(cs.flags), e->b ? "master" : "slave");
		break;
	case EV_DOWN:
		log_printf("own: classic link down, reason 0x%02lx (%s)", UL(e->a), why_words[e->b]);
#if CTRL_HCI
		log_bare("@@OWNCL down t=%lu reason=%02lx why=%s rx=%lu tx=%lu lmprx=%lu lmptx=%lu "
			 "framesout=%lu held=%lu bit0=%lu rxbad=%lu rxempty=%lu rxlong=%lu guard=%lu",
			 UL(ms_of(e->us)), UL(e->a), why_words[e->b], UL(cs.rx), UL(cs.tx), UL(cs.lmp_rx),
			 UL(cs.lmp_tx), UL(cs.frames_out), UL(cs.rx_held), UL(cs.bit0), UL(cs.rx_bad),
			 UL(cs.rx_empty), UL(cs.rx_long), UL(cs.guard));
#else
		ctrl_l2_get(&l);
		log_bare("@@OWNCL down t=%lu reason=%02lx why=%s rx=%lu tx=%lu lmprx=%lu lmptx=%lu "
			 "frames=%lu sent=%lu echoed=%lu bytes=%lu bit0=%lu", UL(ms_of(e->us)), UL(e->a),
			 why_words[e->b], UL(cs.rx), UL(cs.tx), UL(cs.lmp_rx), UL(cs.lmp_tx),
			 UL(cs.frames_in), UL(cs.frames_out), UL(l.data), UL(l.data_bytes), UL(cs.bit0));
#endif
		break;
	case EV_INQ:
		log_bare("@@OWNCL inq t=%lu n=%lu", UL(ms_of(e->us)), UL(cs.inq));
		break;
	case EV_REFUSED:
		log_bare("@@OWNCL refused t=%lu flags=%04lx", UL(ms_of(e->us)),
			 UL((uint32_t)e->a | (uint32_t)e->b << 8));
		break;
#if CTRL_HCI
	case EV_SW:
		log_bare("@@OWNCL switch t=%lu end=%s lt=%lu fhs=%lu", UL(ms_of(e->us)),
			 e->a == SWF_DONE ? "slave" : e->a == SWF_BIT9 ? "bit9" : "late", UL(cs.lt), UL(e->b));
		break;
#endif
	case EV_MUTE:
		log_printf("own: classic link mute over, the link still up (no receive counter %lu of "
			   "%lu)", UL(c->mute_cnt), UL(c->limit));
		log_bare("@@OWNCL mute t=%lu end cnt=%lu limit=%lu", UL(ms_of(e->us)), UL(c->mute_cnt),
			 UL(c->limit));
		break;
	default:
		log_bare("@@OWNCL pico t=%lu fine=%lu", UL(ms_of(e->us)), UL(e->a ? 4999U : 0U));
		break;
	}
}

void ctrl_cl_lines(void)
{
	struct cl_ev e;
	uint32_t s, got;

	while (c) {
		s = crit_enter();
		got = c->ev_r != c->ev_w;
		if (got)
			e = c->ev[c->ev_r++ % EV_N];
		crit_exit(s);
		if (!got)
			break;
		ev_line(&e);
	}
}

uint32_t ctrl_cl_poll(void)
{
	struct cl_pkt p;
	uint32_t s, got, f, cmd, ok;

	if (!c)
		return 0;
	ctrl_cl_lines();
#if CTRL_HCI
	sw_work();
#endif
	if (c->shift_req) {
		f = c->shift_fine;
		cmd = (f ? 0x4000U : 0x4200U) | P << 11;
		WR16(BB_SHIFT_RELOAD, f ? 1U : 0x1386U);
		ok = ctrl_cmd_write(cmd);
		c->shift_req = 0;
		cs.shifts++;
		log_bare("@@OWNCL shift t=%lu fine=%lu reload=%04lx cmd=%04lx rc=%lu", UL(ms_now()), UL(f),
			 UL(f ? 1U : 0x1386U), UL(cmd), UL(ok));
	}
	for (;;) {
		s = crit_enter();
		got = c->rxq_r != c->rxq_w;
		if (got)
			p = c->rxq[c->rxq_r++ % RXQ_N];
		crit_exit(s);
		if (!got)
			break;
		if (c->state != CTRL_CL_UP)
			continue;
		if (p.llid == 3U)
			lmp_rx(p.b, p.n);
#if !CTRL_HCI
		else
			acl_rx(p.llid, p.b, p.n);
#endif
	}
	afh_wrap();
	s = crit_enter();
	if (c->rx_held && c->state == CTRL_CL_UP) {
		c->rx_held = 0;		/* room again: take the held packet */
		rx_take();
		tx_kick();
	}
	crit_exit(s);
#if CTRL_HCI
	hci_poll();
	sp_work();
#endif
	s = crit_enter();
	got = c->state == CTRL_CL_DONE && c->ev_r == c->ev_w;
	crit_exit(s);
	return !got;
}

#if !CTRL_HCI
void ctrl_cl_status(void)
{
	struct ctrl_l2_stats l;
	char addr[18], peer[18], reason[4];
	static const char *const states[] = { "off", "scan", "up", "done" };

	ctrl_l2_get(&l);
	mac_text(addr, bd);
	if (cs.links)
		mac_text(peer, cs.peer);
	else
		fmt_snprintf(peer, sizeof(peer), "-");
	if (cs.why)
		fmt_snprintf(reason, sizeof(reason), "%02lx", UL(cs.reason));
	else
		fmt_snprintf(reason, sizeof(reason), "-");
	log_bare("@@OWNCLASSIC state=%s runs=%lu disc=%lu addr=%s up=%lu links=%lu inq=%lu refused=%lu "
		 "peer=%s lt=%lu cod=%06lx clkofs=%04lx rx=%lu rxempty=%lu rxbad=%lu rxlong=%lu held=%lu "
		 "tx=%lu txbytes=%lu lmprx=%lu lmptx=%lu lmpbad=%lu bit0=%lu pico=%lu shifts=%lu limit=%lu "
		 "supto=%lu tpoll=%lu setup=%lu framesin=%lu framesout=%lu drop=%lu rabad=%lu evlost=%lu "
		 "l2=%lu sig=%lu conn=%lu refusedpsm=%lu cfg=%lu open=%lu echoreq=%lu echoed=%lu bytes=%lu "
		 "reason=%s why=%s afh=%lu afhn=%lu", states[ctrl_cl_state()], UL(cs.runs), UL(cs.disc), addr,
		 UL(cs.up),
		 UL(cs.links), UL(cs.inq), UL(cs.refused), peer, UL(cs.lt), UL(cs.cod), UL(cs.clkofs),
		 UL(cs.rx), UL(cs.rx_empty), UL(cs.rx_bad), UL(cs.rx_long), UL(cs.rx_held), UL(cs.tx),
		 UL(cs.tx_bytes), UL(cs.lmp_rx), UL(cs.lmp_tx), UL(cs.lmp_bad), UL(cs.bit0), UL(cs.pico),
		 UL(cs.shifts), UL(cs.limit), UL(cs.sup_slots), UL(cs.tpoll), UL(cs.setup),
		 UL(cs.frames_in), UL(cs.frames_out), UL(cs.frames_drop), UL(cs.ra_bad), UL(cs.ev_lost),
		 UL(l.frames), UL(l.sig), UL(l.conn_ok), UL(l.conn_refused), UL(l.cfg), UL(l.open),
		 UL(l.echo_req), UL(l.data), UL(l.data_bytes), reason, why_words[cs.why], UL(cs.afh),
		 UL(cs.afhn));
}
#endif
#endif
