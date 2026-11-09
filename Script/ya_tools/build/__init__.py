"""Production build capabilities: the checkout, XMake calls, targets, the lease, the proof.

Nothing here is a test or a probe. The verifiers (wasm frame check, compile probe, smoke runs,
capability gate) are consumers like the CLI is, so a shipped package can never depend on them.
"""
