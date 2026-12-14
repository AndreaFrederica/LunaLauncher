type Login = { serverId: string; username: string; password: string };

export function validServerId(id: string) {
  return /^[A-Za-z0-9]{32}$/.test(id.trim());
}

export function canLogin(form: Login) {
  return validServerId(form.serverId) && !!form.username && !!form.password;
}

export function unifiedPassLogin({ username, password, serverId }: Login) {
  return { type: 'unified-pass', username, password, serverId: serverId.trim() };
}

export function registrationUrl(id: string) {
  return validServerId(id) ? `https://login.mc-user.com:233/${id.trim()}/loginreg` : '';
}
