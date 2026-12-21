<script lang="ts">
  // Conversations: the full list of conversations on its own screen, filtered by the profile
  // pill chosen in the sidebar, with search and New chat. Each
  // conversation links to the Chat screen.
  import Icon from '../components/Icon.svelte';
  import ConversationList from '../components/sidebar/ConversationList.svelte';
  import { href } from '../lib/route';
  import { agent } from '../stores/agent.svelte';
  import { conversationSearch } from '../stores/conversationSearch.svelte';
  import { t } from '../lib/text';


  function newConversation() {
    agent.newConversation();
    location.hash = href('chat');
  }
</script>

<div class="page-col conversations">
  <div class="page-head">
    <h1>{t('nav.conversations')}</h1>
    <button type="button" class="primary" onclick={newConversation}><Icon name="plus" size={16} />{t('conversation.new')}</button>
  </div>

  <label class="search">
    <Icon name="search" size={16} />
    <span class="visually-hidden">{t('conversation.search')}</span>
    <input type="search" placeholder={t('conversation.search')} bind:value={conversationSearch.query} />
  </label>

  <ConversationList query={conversationSearch.query} onNavigate={() => {}} page />
</div>

<style>
  .search {
    display: flex;
    align-items: center;
    gap: var(--s2);
    padding: 0 var(--s3);
    margin-bottom: var(--s3);
    border: var(--edge) solid var(--line-strong);
    border-radius: var(--pill);
    background: var(--bg);
    color: var(--muted);
  }
  .search:focus-within {
    border-color: var(--focus);
    outline: 2px solid var(--focus);
    outline-offset: 0;
  }
  .search input {
    border: none;
    background: transparent;
    padding: 0;
    min-height: 2.5rem;
    width: 100%;
    outline: none;
    color: var(--text);
  }
</style>
