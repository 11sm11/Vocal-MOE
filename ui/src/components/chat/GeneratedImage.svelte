<script lang="ts">
  // An image made on this computer (/imagine, or the model's generate_image tool), shown in the chat.
  let { prompt = '', src, file = '' }: { prompt?: string; src?: string; file?: string } = $props();
</script>

<figure class="generated">
  {#if src}
    <img {src} alt={prompt || file} />
  {/if}
  {#if prompt}<figcaption class="muted small">{prompt}</figcaption>{/if}
</figure>

<style>
  .generated {
    margin: 0;
    display: flex;
    flex-direction: column;
    gap: var(--s1);
    align-self: flex-start;
    max-width: min(100%, 40rem);
  }
  .generated img {
    display: block;
    max-width: 100%;
    max-height: 32rem;
    border-radius: var(--radius);
    border: var(--edge) solid var(--line);
  }
</style>
