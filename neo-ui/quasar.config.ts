import { configure } from 'quasar/wrappers';

export default configure(() => ({
  boot: ['pinia', 'i18n'],
  css: ['app.scss'],
  extras: ['material-icons', 'roboto-font'],
  build: {
    vueRouterMode: 'hash',
    extendViteConf(viteConf) {
      viteConf.build ??= {};
      viteConf.build.chunkSizeWarningLimit = 2000;
      // Load the root's static dependencies in one protocol request. Dynamic
      // shells and pages keep their own chunks and stay lazy.
      viteConf.build.rolldownOptions ??= {};
      viteConf.build.rolldownOptions.output = {
        ...viteConf.build.rolldownOptions.output,
        codeSplitting: { groups: [
          { name: 'neo-root', test: /[\/]NeoRoot\.vue$/, priority: 2, includeDependenciesRecursively: true },
          { name: 'neo-home', test: /[\/]src[\/]App\.vue$/, priority: 1, includeDependenciesRecursively: true },
        ] },
      };
      if (process.send) {
        viteConf.plugins ??= [];
        viteConf.plugins.push({
          name: 'luna-dev-launcher-port',
          configureServer({ httpServer }) {
            httpServer?.once('listening', () => {
              const address = httpServer.address();
              if (address && typeof address !== 'string' && process.connected) {
                process.send?.({ port: address.port });
              }
            });
          },
        });
      }
    },
  },
  devServer: { open: false, port: 9000 },
  framework: { plugins: ['Notify'], config: { brand: { primary: '#6366f1', secondary: '#94a3b8', positive: '#34d399' } } },
  animations: [],
  sourceFiles: { rootComponent: 'src/NeoRoot.vue' }
}));
