type LittleSkinLoginForm = { username: string; password: string; littleSkinMode?: string };

export function littleSkinLogin(form: LittleSkinLoginForm) {
  if (form.littleSkinMode === 'oauth') return { type: 'littleskin' };
  const apiRoot = 'https://littleskin.cn/api/yggdrasil';
  return { type: 'yggdrasil', username: form.username, password: form.password, authUrl: apiRoot, sessionUrl: apiRoot, sourceName: 'LittleSkin', tokenType: 'Standard' };
}

export function isLittleSkinPasswordLogin(form: LittleSkinLoginForm) {
  return form.littleSkinMode !== 'oauth';
}
