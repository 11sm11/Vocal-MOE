<script lang="ts">
  // The compact per-device profile chip ("Who's chatting?" / "Chatting as <Name>") and the
  // Mine / All / person filter pills, in the sidebar right above the Conversations tab. The chosen
  // pill is kept in prefs.profileFilter, so the Conversations screen shows what it selects.
  import Icon from '../Icon.svelte';
  import MemoriesDialog from './MemoriesDialog.svelte';
  import { knownProfiles, type ProfileFilter } from '../../lib/profile';
  import { agent } from '../../stores/agent.svelte';
  import { prefs } from '../../stores/prefs.svelte';
  import { t } from '../../lib/text';

  let editingProfile = $state(false);
  let profileInput = $state('');
  let memoriesOpen = $state(false);

  let people = $derived(knownProfiles(agent.conversations, prefs.profileName));
  let otherPeople = $derived(
    people.filter((p) => !prefs.profileName || p.toLowerCase() !== prefs.profileName.toLowerCase()),
  );
  let showFilterBar = $derived(Boolean(prefs.profileName) || people.length > 0);
  let effectiveFilter = $derived<ProfileFilter>(prefs.effectiveProfileFilter);

  function startProfileEdit() {
    profileInput = prefs.profileName;
    editingProfile = true;
  }
  function commitProfile() {
    const hadName = Boolean(prefs.profileName);
    prefs.setProfileName(profileInput);
    editingProfile = false;
    if (prefs.profileName && !hadName) prefs.profileFilter = 'mine';
    else if (!prefs.profileName && prefs.profileFilter === 'mine') prefs.profileFilter = 'all';
  }
  function clearProfile() {
    prefs.setProfileName('');
    profileInput = '';
    editingProfile = false;
    if (prefs.profileFilter === 'mine') prefs.profileFilter = 'all';
  }
</script>

<div class="profile-bar">
  {#if editingProfile}
    <form
      class="profile-form"
      onsubmit={(e) => {
        e.preventDefault();
        commitProfile();
      }}
    >
      <label class="visually-hidden" for="profile-name-input">{t('profile.who')}</label>
      <!-- svelte-ignore a11y_autofocus -->
      <input
        id="profile-name-input"
        type="text"
        maxlength="32"
        placeholder={t('profile.placeholder')}
        bind:value={profileInput}
        autofocus
        onkeydown={(e) => e.key === 'Escape' && (editingProfile = false)}
      />
      <button type="submit" class="ghost icon tiny" title={t('action.save')} aria-label={t('action.save')}>
        <Icon name="check" size={14} />
      </button>
      {#if prefs.profileName}
        <button type="button" class="ghost icon tiny" title={t('profile.clear')} aria-label={t('profile.clear')} onclick={clearProfile}>
          <Icon name="close" size={14} />
        </button>
      {/if}
    </form>
  {:else}
    <button
      type="button"
      class="profile-chip"
      class:active={Boolean(prefs.profileName)}
      title={prefs.profileName ? t('profile.edit') : t('profile.who')}
      onclick={startProfileEdit}
    >
      <Icon name="user" size={14} />
      <span class="profile-label">
        {prefs.profileName ? t('profile.chattingAs', { name: prefs.profileName }) : t('profile.who')}
      </span>
      <Icon name="edit" size={13} />
    </button>
  {/if}

  <button type="button" class="profile-chip memories-button" title={t('memories.title')} onclick={() => (memoriesOpen = true)}>
    <Icon name="edit" size={14} />
    <span class="profile-label">{t('memories.button')}</span>
  </button>

  {#if showFilterBar}
    <div class="filter-pills" role="group" aria-label={t('profile.filter')}>
      {#if prefs.profileName}
        <button
          type="button"
          class="pill"
          class:selected={effectiveFilter === 'mine'}
          onclick={() => (prefs.profileFilter = 'mine')}
        >{t('profile.filter.mine')}</button>
      {/if}
      <button
        type="button"
        class="pill"
        class:selected={effectiveFilter === 'all'}
        onclick={() => (prefs.profileFilter = 'all')}
      >{t('profile.filter.all')}</button>
      {#each otherPeople as person (person)}
        <button
          type="button"
          class="pill"
          class:selected={effectiveFilter.toLowerCase() === person.toLowerCase()}
          onclick={() => (prefs.profileFilter = person)}
        >{person}</button>
      {/each}
    </div>
  {/if}
</div>

<MemoriesDialog bind:open={memoriesOpen} />

<style>
  .profile-bar {
    display: flex;
    flex-direction: column;
    gap: var(--s1);
    padding: var(--s1) 0;
  }
  .profile-chip {
    display: flex;
    align-items: center;
    gap: var(--s1);
    width: 100%;
    min-height: 2rem;
    padding: 0 var(--s2);
    border: var(--edge) solid var(--line);
    border-radius: var(--radius);
    background: transparent;
    color: var(--muted);
    font-size: var(--fs-xs);
    font-weight: 500;
    justify-content: flex-start;
  }
  .profile-chip:hover {
    background: var(--hover);
    color: var(--text);
  }
  .profile-chip.active {
    color: var(--text);
    background: var(--shell-2);
  }
  .profile-label {
    flex: 1;
    min-width: 0;
    text-align: left;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .profile-form {
    display: flex;
    align-items: center;
    gap: 2px;
  }
  .profile-form input {
    flex: 1;
    min-width: 0;
    min-height: 2rem;
    padding: 0 var(--s2);
    font-size: var(--fs-xs);
  }
  .filter-pills {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
  }
  .pill {
    min-height: 1.5rem;
    padding: 0 var(--s2);
    border: var(--edge) solid var(--line);
    border-radius: var(--pill);
    background: transparent;
    color: var(--muted);
    font-size: var(--fs-xs);
    font-weight: 500;
  }
  .pill:hover {
    background: var(--hover);
    color: var(--text);
  }
  .pill.selected {
    background: var(--on-shell);
    border-color: var(--on-shell);
    color: var(--shell);
    font-weight: 600;
  }
</style>
