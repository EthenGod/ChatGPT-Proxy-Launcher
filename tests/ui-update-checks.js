// SPDX-License-Identifier: GPL-3.0-only
// Playwright CLI. Use a fresh -Functional -UpdateFixture session in Simplified Chinese.
async page => {
  if (page.url() !== 'http://tauri.localhost/') throw Error('Expected the embedded setup app');
  const button = (name, root = page) => root.getByRole('button', {name, exact: true});
  const item = name => page.getByRole('menuitemradio', {name, exact: true});
  const dialog = page.locator('.dialog[role="dialog"]');
  const check = (value, message) => { if (!value) throw Error(message); };
  const closeDialog = async () => {
    await button('知道了', dialog).click();
    await dialog.waitFor({state: 'detached'});
  };
  const choose = async (control, value) => {
    await control.click();
    // Real pointer hit testing catches a popup painted underneath the modal.
    await item(value).click({timeout: 3000});
    await page.locator('.menu-popup').waitFor({state: 'detached'});
    check(await control.innerText() === value, 'Selection lost: ' + value);
  };

  await button('高级设置').click();
  const path = await page.getByRole('textbox', {name: '部署目录'}).inputValue();
  check(/\/work\/ui-functional-tests\/[a-f0-9]{32}\/state$/i.test(path.replaceAll('\\', '/'))
    && await page.getByText('尚未部署', {exact: true}).isVisible(), 'Refusing to save outside a fresh isolated session');

  await button('配置器更新').click();
  await choose(button('更新范围'), '包含测试版');
  await button('检查更新').click();
  await page.getByText('配置器已是最新版').waitFor();
  check(await button('更新范围').innerText() === '包含测试版', 'Manual check reset channel');
  await button('部署并保存').click();
  await closeDialog();
  await button('重试添加更新检查').click();

  const open = () => button('启动器更新检查 已适配').click();
  const channel = button('提醒范围', dialog), hours = button('检查间隔', dialog);
  const save = button('保存更改', dialog);
  const write = async () => {
    await save.click();
    await dialog.getByText('已保存，下次启动时生效。').waitFor();
    check(await save.isDisabled(), 'Saved settings still dirty');
    await closeDialog();
    await open();
  };
  await open();
  await channel.waitFor();
  check(await save.isDisabled(), 'Fresh settings dirty');
  await choose(channel, '仅正式版');
  await choose(hours, '每 3 天');
  await write();
  check(await channel.innerText() === '仅正式版' && await hours.innerText() === '每 3 天', 'Settings did not persist');

  await hours.click();
  await page.keyboard.press('Escape');
  await page.locator('.menu-popup').waitFor({state: 'detached'});
  check(await dialog.isVisible(), 'Closing the menu also closed details');
  await hours.press('Enter');
  await item('每次启动').waitFor();
  await page.keyboard.press('Home');
  await page.keyboard.press('Enter');
  await page.locator('.menu-popup').waitFor({state: 'detached'});
  // A focus tooltip for the interval must not intercept clicks on the channel.
  await choose(channel, '仅重要更新');
  await write();
  check(await channel.innerText() === '仅重要更新' && await hours.innerText() === '每次启动', 'Keyboard change lost');
  await closeDialog();
  check(await button('更新范围').innerText() === '包含测试版', 'Startup settings changed the setup channel');
  return 'PASS independent setup and startup checks, mouse, keyboard, Escape and two saves through the native bridge';
}
