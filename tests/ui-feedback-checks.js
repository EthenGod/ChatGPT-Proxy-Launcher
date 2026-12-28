// SPDX-License-Identifier: GPL-3.0-only
// Playwright CLI run-code, only on the standalone sample. No native clipboard or log.
async page => {
  const url = new URL(page.url());
  if (url.origin !== 'http://tauri.localhost' || url.pathname !== '/prototype.html' || url.searchParams.get('scenario') !== 'programs') {
    throw Error('Expected the standalone sample');
  }
  // A new document is essential. The first open once skipped the transition.
  await page.reload();
  const trigger = page.locator('.report-button');
  await trigger.scrollIntoViewIfNeeded();
  await page.waitForFunction(() => document.querySelector('.report-button:enabled'));
  const measure = close => page.evaluate(async closing => {
    const preview = () => document.querySelector('.feedback-preview')?.textContent;
    const before = preview();
    const start = performance.now();
    let moving = 0, lost = 0, frames = 0;
    document.querySelector(closing ? '.dialog-actions button' : '.report-button').click();
    while (performance.now() - start < 2000) {
      await new Promise(resolve => requestAnimationFrame(resolve));
      const popup = document.querySelector('.dialog');
      if (!popup && closing) return { frames, moving, lost };
      if (!popup) continue;
      ++frames;
      const opacity = Number(getComputedStyle(popup).opacity);
      if (opacity > 0 && opacity < 1) ++moving;
      if (opacity > 0 && (!preview() || (closing && preview() !== before))) ++lost;
      if (!closing && opacity === 1 && !popup.hasAttribute('data-starting-style')) return { frames, moving, lost };
    }
    throw Error('Popup did not settle');
  }, close);
  const results = [];
  try {
    for (const mode of ['first', 'repeat', 'reduced']) {
      const reduced = mode === 'reduced';
      await page.emulateMedia({ reducedMotion: reduced ? 'reduce' : 'no-preference' });
      const enter = await measure(false);
      const controls = page.locator('.feedback-options [role=switch]');
      await controls.nth(1).waitFor();
      if (await controls.first().getAttribute('aria-checked') !== 'true' ||
          await controls.nth(1).getAttribute('aria-checked') !== 'false') throw Error('Incorrect initial record or inclusion setting');
      await controls.nth(1).click();
      await page.waitForFunction(() => document.querySelector('.feedback-preview')?.textContent.includes('toast-accepted'));
      const exit = await measure(true);
      const result = { mode, enter, exit };
      if (enter.lost || exit.lost || [enter, exit].some(sample => (sample.moving > 0) === reduced)) {
        throw Error('Unexpected feedback transition ' + JSON.stringify(result));
      }
      results.push(result);
    }
    return results;
  } finally {
    await page.emulateMedia({ reducedMotion: null });
  }
}
