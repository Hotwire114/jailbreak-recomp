"""cdrom.c recipe: no "due now" CD deadline for an interrupt that has already been raised.

cdrom_cycles_to_irq() tells the device scheduler (psx_cycles.c) how far away the CD drive's
next event is. Its first check, "armed response awaiting presentation", returned 0 (due now)
for as long as the CD's interrupt flag stayed set and enabled, also AFTER present_cdrom_irq()
had raised it to the interrupt controller and latched it (cdrom_intc_request_latched). Until
the game acknowledged the CD, every guest instruction or so then hit a deadline and the
scheduler caught every device up (timers, CD, DMA, SPU, SIO): about 5 million catch-ups a
second in a race, the largest single cost of the game thread (measured 2 Dec 2026, WSL lane,
counters in psx_devices_service_to_now: 1.0 M services / 2 s, CD the deadline for 1.1 M of
the 1.2 M deadline picks, its value 0-1 cycles for nearly all of them).

A latched interrupt has nothing more to present. The latch is cleared only by set_irq() (a new
CD interrupt, raised inside cdrom_advance, after which the scheduler recomputes the deadline),
by the guest's controller acknowledge (a CD register write: memory.c's MMIO wrapper syncs the
devices and recomputes the deadline) and by a reset. So skipping the check while latched
loses no event and changes nothing the game can see; it only stops the empty catch-ups.
"""

def _sub(src, old, new):
    if src.count(old) != 1:
        raise RuntimeError(f'cdrom_fast: expected one match for {old[:70]!r}, found {src.count(old)}')
    return src.replace(old, new)

def extend(src):
    return _sub(src,
        '''    /* Armed response awaiting presentation (raises bit2 at present_due). */
    if (cdrom_irq_mask_matches_reason(irq_enable, irq_flag)) {''',
        '''    /* Armed response awaiting presentation (raises bit2 at present_due). Once
     * presented (latched) there is nothing left to present until the latch is
     * cleared by an MMIO ack or a new set_irq: no deadline (cdrom_fast.py). */
    if (!cdrom_intc_request_latched &&
        cdrom_irq_mask_matches_reason(irq_enable, irq_flag)) {''')

if __name__ == '__main__':
    import sys
    open(sys.argv[2], 'w').write(extend(open(sys.argv[1]).read()))
