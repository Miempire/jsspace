/// Shared server configuration; deliberately independent of the shell and bridges.
const String kServerUrl = String.fromEnvironment(
  'JSSPACE_SERVER_URL',
  defaultValue: 'https://jsspace.xyz:6443',
);
