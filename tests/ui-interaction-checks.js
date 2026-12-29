// SPDX-License-Identifier: GPL-3.0-only
// Playwright CLI run-code: attach only to ui-prototype-tests.ps1 -Functional -RemoteDebugging.
// All input and preference changes stay in that isolated test process. Never click Save here.
async page => {
  if (page.url() !== 'http://tauri.localhost/') throw Error('Expected the embedded operational page');
  const errors = [], onError = error => errors.push(error.message);
  page.on('pageerror', onError);
  const cdp = await page.context().newCDPSession(page);
  const settle = async () => {
    await page.waitForFunction(() => !document.documentElement.dataset.appearanceTransition
      && !document.querySelector('.menu-popup, .dialog')
      && document.getAnimations().every(a => a.playState !== 'running' || a.animationName === 'project-breathe'));
  };
  const language = async (label, tag) => {
    if (await page.evaluate(() => document.documentElement.lang) === tag) return;
    await page.getByRole('button', {name: /^(语言|Language|言語)$/}).click();
    await page.getByRole('menuitemradio', {name: label, exact: true}).click();
    await page.waitForFunction(expected => document.documentElement.lang === expected, tag);
    await settle();
  };
  const theme = async dark => {
    if (await page.evaluate(() => document.documentElement.classList.contains('dark')) === dark) return;
    await page.locator('.appearance-controls button').nth(1).click();
    await page.waitForFunction(expected => document.documentElement.classList.contains('dark') === expected, dark);
    await settle();
  };
  const layout = () => page.evaluate(() => {
    const within = element => {
      const rect = element.getBoundingClientRect();
      return rect.width > 0 && rect.height > 0 && rect.left >= -1 && rect.right <= innerWidth + 1
        && rect.top >= -1 && rect.bottom <= innerHeight + 1;
    };
    const footer = document.querySelector('.settings-footer');
    const actions = [...footer.querySelectorAll('button')];
    const leaked = [...document.querySelectorAll('[style]')].filter(element =>
      element.style.viewTransitionName || element.style.getPropertyValue('transition') === 'none');
    return {width: innerWidth, height: innerHeight, dpr: devicePixelRatio,
      overflow: document.documentElement.scrollWidth > innerWidth,
      footerVisible: within(footer) && actions.every(within), leakedStyles: leaked.length,
      language: document.documentElement.lang, dark: document.documentElement.classList.contains('dark'),
      elements: document.getElementsByTagName('*').length, sheets: document.styleSheets.length};
  });
  const retained = async () => {
    await page.waitForFunction(() => !document.querySelector('.footer-actions .primary-button')?.disabled);
    // Sample the settled form; tooltips and pending validation have their own nodes.
    await page.mouse.move(2, 2);
    await page.locator('.tooltip-popup').waitFor({state: 'detached'});
    await settle();
    await cdp.send('HeapProfiler.collectGarbage');
    return {...await cdp.send('Memory.getDOMCounters'), ...await cdp.send('Runtime.getHeapUsage'), layout: await layout()};
  };
  try {
    const advanced = page.locator('.advanced-trigger');
    if (await advanced.getAttribute('aria-expanded') !== 'true') await advanced.click();
    const directory = await page.locator('.advanced-card input').first().inputValue();
    if (!/\/work\/ui-functional-tests\/[a-f0-9]{32}\/state$/i.test(directory.replaceAll('\\', '/'))) {
      throw Error('Refusing preference changes outside an isolated functional session');
    }
    if (await page.locator('.section-heading .switch').getAttribute('aria-checked') !== 'true') {
      await page.locator('.section-heading .switch').click();
      await page.waitForFunction(() => document.querySelector('#proxy-port')?.value !== '');
    }
    const extra = page.locator('.advanced-card input').nth(2);
    const literal = '"" "中文 参数" "quote\\"end"';
    await extra.fill(literal);
    await page.waitForFunction(() => !document.querySelector('.footer-actions .primary-button')?.disabled);
    // Let the one-shot detection notice finish before comparing persistent UI resources.
    const dismiss = page.locator('.notice-close');
    if (await dismiss.isVisible()) await dismiss.click();
    await settle();
    // Offscreen motion must pause even when the main window is still active.
    const viewport = page.locator('.settings-scroll > .scroll-viewport');
    const heart = page.locator('.project-button');
    await viewport.evaluate(el => el.scrollTo({top: el.scrollHeight, behavior: 'instant'}));
    if (await heart.evaluate(el => el.getBoundingClientRect().bottom < 0)) {
      await page.waitForFunction(() => {
        const style = getComputedStyle(document.querySelector('.project-button'), '::before');
        return style.animationName === 'none' || style.animationPlayState === 'paused';
      }, null, {timeout: 2000});
    }
    await viewport.evaluate(el => el.scrollTo({top: 0, behavior: 'instant'}));
    await page.waitForFunction(() => !document.hasFocus() || !document.querySelector('.project-button').hasAttribute('data-motion-paused'), null, {timeout: 2000});
    const languages = [['简体中文', 'zh-CN'], ['English', 'en-US'], ['日本語', 'ja-JP']];
    const matrix = [];
    for (const scale of [1, 1.5, 2]) {
      // Zero dimensions retain the actual native window size. Only rendering density is emulated.
      await cdp.send('Emulation.setDeviceMetricsOverride', {width: 0, height: 0, deviceScaleFactor: scale, mobile: false});
      for (const dark of [true, false]) {
        await theme(dark);
        for (const [label, tag] of languages) {
          await language(label, tag);
          const state = await layout();
          if (state.overflow || !state.footerVisible || state.leakedStyles || state.dpr !== scale) throw Error(JSON.stringify(state));
          if (await extra.inputValue() !== literal) throw Error('Appearance change lost input');
          const help = page.locator('.section-heading .help-button');
          await help.click();
          const dialog = page.getByRole('dialog');
          await dialog.waitFor({state: 'visible'});
          await page.waitForFunction(() => document.querySelector('.dialog')?.getAnimations().every(animation => animation.playState !== 'running'));
          const buttonsVisible = await page.locator('.dialog-actions').evaluate(element => {
            const r = element.getBoundingClientRect();
            return r.top >= 0 && r.bottom <= innerHeight && r.left >= 0 && r.right <= innerWidth;
          });
          if (!buttonsVisible) throw Error('Dialog actions clipped');
          await page.keyboard.press('Escape');
          await dialog.waitFor({state: 'detached'});
          if (!await help.evaluate(element => element === document.activeElement)) throw Error('Help did not restore keyboard focus');
          matrix.push({...state, dialogActionsVisible: buttonsVisible});
        }
      }
    }
    await cdp.send('Emulation.clearDeviceMetricsOverride');
    await language('简体中文', 'zh-CN'); await theme(true);
    const cycleAdvanced = async () => {
      await advanced.click(); await advanced.click();
      await settle();
    };
    // Match the last round's protocol, expanded panel, focus and scroll position.
    const http = page.getByRole('radio', {name: 'HTTP', exact: true});
    await http.click();
    await cycleAdvanced();
    // The three languages, two themes and three protocols return to the same
    // state every six rounds. Compare settled samples, including the warm-up.
    const before = await retained(), checkpoints = [];
    const cycle = 6, repeatedRounds = 5 * cycle;
    for (let round = 0; round < repeatedRounds; round++) {
      const [label, tag] = languages[(round + 1) % languages.length];
      await language(label, tag); await theme(round % 2 === 1);
      await page.getByRole('radio', {name: ['HTTPS', 'SOCKS5', 'HTTP'][round % 3], exact: true}).click();
      await cycleAdvanced();
      if (await extra.inputValue() !== literal) throw Error('Repeated operations lost input');
      if ((round + 1) % cycle !== 0) continue;
      const sample = await retained();
      if (sample.layout.language !== before.layout.language || sample.layout.dark !== before.layout.dark ||
          await http.getAttribute('aria-checked') !== 'true')
        throw Error('Repeated operations did not return to the baseline');
      if (sample.layout.sheets !== before.layout.sheets || sample.layout.leakedStyles)
        throw Error('Temporary appearance styles accumulated');
      if (sample.documents !== before.documents || sample.nodes > before.nodes + 20 ||
          sample.jsEventListeners > before.jsEventListeners + 20)
        throw Error(JSON.stringify({message: 'Retained DOM resources increased', round: round + 1, before, sample}));
      checkpoints.push({round: round + 1, ...sample});
    }
    await http.click();
    await page.keyboard.press('ArrowRight');
    if (await page.getByRole('radio', {name: 'HTTPS', exact: true}).getAttribute('aria-checked') !== 'true') throw Error('Protocol arrow key failed');
    await page.keyboard.press('ArrowLeft');
    const startup = page.locator('.setting-row .switch').first();
    const checked = await startup.getAttribute('aria-checked');
    await page.locator('.setting-label [data-motion-text]').first().click();
    if (await startup.getAttribute('aria-checked') !== checked) throw Error('Option text toggled the switch');
    await startup.click(); await page.keyboard.press('Space');
    if (await startup.getAttribute('aria-checked') !== checked) throw Error('Switch Space behavior changed');
    await page.keyboard.press('Enter');
    if (await startup.getAttribute('aria-checked') === checked) throw Error('Switch Enter key failed');
    await page.keyboard.press('Enter');
    if (await startup.getAttribute('aria-checked') !== checked) throw Error('Switch failed to return to the original value');
    await page.waitForFunction(() => !document.querySelector('.footer-actions .primary-button')?.disabled);
    if (errors.length) throw Error(JSON.stringify(errors));
    const after = checkpoints.pop();
    return {matrix, repeatedRounds, before, checkpoints, after, errors};
  } finally {
    await cdp.send('Emulation.clearDeviceMetricsOverride');
    await cdp.detach();
    page.off('pageerror', onError);
  }
}
