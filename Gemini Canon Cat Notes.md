Building a Canon Cat emulator—or porting an existing core into a standalone macOS/Windows app—is a very achievable retrocomputing project because the 1987 Jef Raskin machine has a compact, clean architecture compared to contemporary workstations.

### **1\. Target Hardware Architecture**

The Canon Cat runs on a minimal set of components centered around a 16-bit Motorola processor:

* **CPU:** Motorola 68000 running at 5 MHz (no MMU or FPU).  
* **Memory:** 256 KB of battery-backed SRAM (which holds the persistent user document/workspace) and 256 KB of mask ROM containing the Forth-based OS and UI.  
* **Display:** 9-inch monochrome CRT rendering 672 × 344 pixels (80 × 24 character grid) mapped directly from a framebuffer in RAM, refreshed at 60 Hz with a matching 60 Hz vertical blanking interrupt.  
* **Storage:** Custom 3.5-inch single-sided floppy drive using a proprietary software-driven GCR scheme (256 KB capacity) handled directly by the 68000 via a VIA (6522) and custom gate array logic rather than a standard Western Digital FDC.  
* **Audio & I/O:** Simple square-wave/tone generator for keyclicks and beeps, RS-232 serial port, Centronics parallel port, and a custom keyboard matrix featuring the two signature thumb-operated **Leap** keys.

### **2\. Core Implementation Path**

Rather than writing a 68000 CPU core from scratch, integrate a proven open-source C/C++ CPU engine and build the Cat's memory map and peripherals around it:

> 1. **Select a 68000 CPU Core:**  
   * **Musashi** (C): The industry standard used in MAME and many standalone 68k emulators. Easy to integrate via m68k\_execute() and memory read/write callbacks.  
   * **Moira** (C++): Cycle-accurate and clean to embed if you prefer modern C++.  
> 2. **Map the Address Space:**  
   * Implement the m68k\_read\_memory\_8/16/32 and m68k\_write\_memory\_8/16/32 handlers using the address decoding table from Cat Hardware Schematics.pdf and Cat Workshop Manual.pdf.  
   * Route ROM reads (\$000000–\$03FFFF), SRAM reads/writes, video framebuffer memory, and memory-mapped I/O registers (6522 VIA, ACIA serial, and the custom gate array).  
   * Note that the 68000 fetches its initial SSP and Program Counter from \$000000–\$000007 on reset, so the ROM must be overlaid at \$000000 during boot.  
> 3. **Emulate Interrupts & Video:**  
   * Step the 68000 for roughly 83,333 cycles per frame (5,000,000 Hz ÷ 60 Hz).  
   * At the end of each frame, read the 672 × 344 1-bit-per-pixel bitmap from the RAM framebuffer and blit it to an SDL2 texture.  
   * Trigger the 60 Hz vertical blanking interrupt on the appropriate 68000 IPL line; the Cat's Forth kernel relies on this heartbeat for cursor blinking, keyboard scanning, and serial/disk timing.  
> 4. **Implement Keyboard & Leap Keys:**  
   * The Cat's editor ("SwyftCard" heritage) lives and dies by the **Use Front** key and the left/right **Leap** keys.  
   * Map host modifier keys (such as Left/Right Command or Alt) directly to the dedicated hardware matrix positions for Leap Left, Leap Right, and Use Front so thumb-chording works naturally on a modern keyboard.  
> 5. **Handle Persistent SRAM & Floppy Images:**  
   * Serialize the 256 KB SRAM array to a local file on exit and reload it on boot—this preserves the Cat's signature "instant-on" workspace without needing floppy emulation on day one.  
   * Once the OS boots to the text screen, add support for raw .img floppy sector/track bitstreams via the gate array shift registers.

### **3\. Reference Implementations & Documentation**

* **MAME (src/mame/canon/cat.cpp):** MAME already includes a working Canon Cat driver (cat). Inspecting cat.cpp is the fastest way to verify the exact memory map, IRQ levels, gate array register bits, and keyboard matrix wiring.  
* **Documentation & ROMs:** Use the Cat Hardware Schematics.pdf, Cat Workshop Manual.pdf, and the dumped mask ROM images (typically split into low/high byte EPROMs, e.g., r71-0468 / r71-0469 or similar revisions depending on firmware version) from the Internet Archive Canon Cat collection alongside the Forth kernel source listings (Cat Editor Documentation.pdf) to trace boot routines if the CPU hangs waiting on a hardware handshake.

### **Suggested Build Milestones**

> 1. **Milestone 1:** Wire Musashi \+ 256 KB ROM \+ 256 KB RAM \+ SDL2 framebuffer window. Verify that the 68000 boots and draws the initial black-and-white workspace screen.  
> 2. **Milestone 2:** Add the 60 Hz VBLANK interrupt and 6522 VIA timer registers so the cursor blinks and the OS enters its main input loop.  
> 3. **Milestone 3:** Wire the keyboard matrix (including Leap Left/Right and Use Front) and persist the 256 KB SRAM file to disk.  
> 4. **Milestone 4:** Add floppy disk image loading/saving and square-wave audio output.