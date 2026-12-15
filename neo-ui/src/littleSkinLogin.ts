type LittleSkinLoginForm = { username: string; password: string; littleSkinMode?: string };

export function littleSkinLogin(form: LittleSkinLoginForm) {
  if (form.littleSkinMode === 'oauth') return { type: 'littleskin' };
  const apiRoot = 'https://littleskin.cn/api/yggdrasil';
  return { type: 'yggdrasil', username: form.username, password: form.password, authUrl: apiRoot, sessionUrl: apiRoot, sourceName: 'LittleSkin', tokenType: 'Standard' };
}

export function isLittleSkinPasswordLogin(form: LittleSkinLoginForm) {
  return form.littleSkinMode !== 'oauth';
}

// Only translate the specific backend diagnosis. Other 403s have unrelated causes.
export function isLittleSkinEmailVerificationError(type: string, form: LittleSkinLoginForm, message: string) {
  return type === 'littleskin' && isLittleSkinPasswordLogin(form) &&
    message.includes('The provider requires email verification (HTTP 403).');
}
