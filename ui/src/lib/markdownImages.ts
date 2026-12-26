import { acquireGeneratedImage, generatedImageFile } from './generatedImageCache';
import { imageGen, imageGenAvailable, webChatImages } from './imageGen';

/** Loads only the generated images that the Markdown sanitiser marked. */
export function markdownImages(node: HTMLElement, _html: string) {
  let releases: (() => void)[] = [];
  let generation = 0;
  let destroyed = false;

  const clear = () => {
    generation++;
    for (const release of releases) release();
    releases = [];
  };

  const load = () => {
    if (destroyed) return;
    clear();
    const current = generation;
    for (const el of node.querySelectorAll<HTMLElement>('[data-generated-image]')) {
      const file = el.getAttribute('data-generated-image') ?? '';
      let promise: Promise<string>;
      if (webChatImages()) {
        const image = acquireGeneratedImage(file);
        releases.push(image.release);
        promise = image.promise;
      } else if (imageGenAvailable()) {
        promise = imageGen.read(file);
      } else continue;
      promise.then(
        (url) => {
          if (destroyed || current !== generation || !url || !el.isConnected) return;
          if (el.tagName === 'IMG') el.setAttribute('src', url);
          else if (el.tagName === 'A') {
            el.setAttribute('href', url);
            el.setAttribute('download', file);
          }
        },
        () => {},
      );
    }
  };

  // The action runs when the element is created; wait until it is in the document.
  queueMicrotask(load);
  return {
    update: () => {
      clear();
      queueMicrotask(load);
    },
    destroy: () => {
      destroyed = true;
      clear();
    },
  };
}

export { generatedImageFile };
