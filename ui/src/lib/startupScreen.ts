// The screen the window opens on. With no screen named in the address, that is a new conversation,
// and the model loaded at startup (Settings > App > Load at startup) does not take it to the Wizard
// the way a load started later does.

/** True when the window opened with no screen named in the address. */
export function openedOnDefault(hash: string): boolean {
  return !hash;
}

/**
 * Whether a load or measurement that starts leaves the screen where it is: only the startup load,
 * while the window is still on the new conversation it opened on.
 */
export function keepsStartupConversation(startupPending: boolean, route: string): boolean {
  return startupPending && route === 'chat';
}
