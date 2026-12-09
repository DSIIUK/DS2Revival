"""Mirror main and v* tags from Forgejo CI (SHA-1) to a GitHub repository (SHA-256).

usage: python3 tools/ci_mirror_github.py [OWNER/REPO]
Reads MIRROR_GITHUB_TOKEN from the environment (skips cleanly if unset).
"""
import base64
import os
import subprocess
import sys
import tempfile


def main():
    repo = sys.argv[1] if len(sys.argv) > 1 else 'DSIIUK/DS2Revival'
    token = os.environ.get('MIRROR_GITHUB_TOKEN', '').strip()
    if not token:
        print('MIRROR_GITHUB_TOKEN is not set; skipping GitHub mirror')
        return
    owner = repo.split('/', 1)[0]
    auth_b64 = base64.b64encode((owner + ':' + token).encode('utf-8')).decode('ascii')

    # Ensure full history and tags are available in the CI checkout
    is_shallow = subprocess.run(['git', 'rev-parse', '--is-shallow-repository'], capture_output=True, text=True).stdout.strip()
    if is_shallow == 'true':
        subprocess.run(['git', 'fetch', '--unshallow', '--tags'], check=True)
    else:
        subprocess.run(['git', 'fetch', '--tags'], check=True)

    with tempfile.TemporaryDirectory() as tmp:
        dst = os.path.join(tmp, 'mirror-sha256.git')
        subprocess.run(['git', 'init', '--bare', '-q', '--object-format=sha256', dst], check=True)
        exp = subprocess.Popen(['git', 'fast-export', '--all'], stdout=subprocess.PIPE)
        imp = subprocess.Popen(['git', '-C', dst, 'fast-import', '--quiet'], stdin=exp.stdout)
        exp.stdout.close()
        rc_imp = imp.wait()
        rc_exp = exp.wait()
        if rc_exp or rc_imp:
            sys.exit(f'fast-export/import failed: exp={rc_exp} imp={rc_imp}')

        subprocess.run(['git', '-C', dst, 'config', 'http.https://github.com/.extraheader', 'AUTHORIZATION: basic ' + auth_b64], check=True)
        env = dict(os.environ, GIT_TERMINAL_PROMPT='0', GCM_INTERACTIVE='never')
        url = f'https://github.com/{repo}.git'
        # A tag build's checkout has the tag but no local main: push only what is there (a missing refspec fails the whole push).
        have_main = subprocess.run(['git', '-C', dst, 'rev-parse', '-q', '--verify', 'refs/heads/main'], capture_output=True).returncode == 0
        refs = (['refs/heads/main'] if have_main else []) + ['refs/tags/*']
        if not have_main:
            print('no local main in this checkout (a tag build): pushing tags only')
        p = subprocess.run(['git', '-C', dst, 'push', '--force', url] + refs, env=env, capture_output=True, text=True)
        if p.stdout:
            print(p.stdout.strip())
        if p.stderr:
            print(p.stderr.strip())
        if p.returncode != 0:
            sys.exit(f'git push to {repo} failed with rc={p.returncode}')
    print('Mirrored main and tags to', repo)


if __name__ == '__main__':
    main()
