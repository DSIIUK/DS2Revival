"""Mirror main and v* tags from Forgejo CI (SHA-1) to a GitHub repository (SHA-256).

usage: python3 tools/ci_mirror_github.py [OWNER/REPO]
Reads MIRROR_GITHUB_TOKEN from the environment (skips cleanly if unset).
"""
if __name__ == '__main__' and {'-h', '--help'} & {*__import__('sys').argv[1:]}: print(__doc__); raise SystemExit
import base64
import os
import subprocess
import sys
import tempfile


# Only the public export (tools/export_public.py: its own history, these top-level entries) may ever reach GitHub. The same workflow
# file also runs in the private repository, whose history holds the decompilation, the server and the agent skills: refuse there.
PUBLIC_TOP = {'.forgejo', '.gitignore', '.gitattributes', 'README.md', 'mods', 'tools'}


def private_paths():
    """top-level paths in ANY commit of the history fast-export would send that are not part of the public export"""
    p = subprocess.run(['git', 'log', '--all', '--format=', '--name-only'], capture_output=True, text=True, check=True)
    return sorted({line.split('/', 1)[0] for line in p.stdout.splitlines() if line.strip()} - PUBLIC_TOP)


# The public identity (tools/export_public.py ALIAS): every author, committer and tagger in the mirrored history must use it.
PUBLIC_EMAILS = {'contact@dsii.uk'}
PUBLIC_NAMES = {'DS2Revival'}   # exact names only: an allow-list, so this public file names no private identity


def private_identities():
    """names/e-mails in the history that are not the public identity (commit authors and committers, annotated tag taggers)"""
    out = set()
    log = subprocess.run(['git', 'log', '--all', '--format=%an%x00%ae%x00%cn%x00%ce'], capture_output=True, text=True, check=True).stdout
    tags = subprocess.run(['git', 'for-each-ref', 'refs/tags', '--format=%(taggername)%00%(taggeremail)'], capture_output=True, text=True, check=True).stdout
    for line in log.splitlines() + tags.splitlines():
        f = line.split('\0')
        for name, email in zip(f[0::2], f[1::2]):
            email = email.strip('<>').lower()
            if not name and not email:   # a lightweight tag has no tagger
                continue
            if email not in PUBLIC_EMAILS or name not in PUBLIC_NAMES:
                out.add(email or name)
    return sorted(out)


def main():
    repo = sys.argv[1] if len(sys.argv) > 1 else 'DSIIUK/DS2Revival'
    bad = private_paths()
    if bad:
        print('refusing to mirror: this history has paths outside the public export (%s); only the public repository '
              '(tools/export_public.py) is mirrored' % ', '.join(bad[:12]))
        return
    who = private_identities()
    if who:
        print('refusing to mirror: %d author/committer/tagger identit%s in this history %s not the public one (%s)'
              % (len(who), 'y' if len(who) == 1 else 'ies', 'is' if len(who) == 1 else 'are', ', '.join(sorted(PUBLIC_EMAILS))))
        return
    token = os.environ.get('MIRROR_GITHUB_TOKEN', '').strip()
    if not token:
        print('MIRROR_GITHUB_TOKEN is not set; skipping GitHub mirror')
        return
    owner = repo.split('/', 1)[0]
    auth_b64 = base64.b64encode((owner + ':' + token).encode('utf-8')).decode('ascii')

    # Ensure full history and tags are available in the CI checkout
    is_shallow = subprocess.run(['git', 'rev-parse', '--is-shallow-repository'], capture_output=True, text=True).stdout.strip()
    if is_shallow == 'true':
        subprocess.run(['git', 'fetch', '--unshallow', '--tags', '--force'], check=True)
    else:
        subprocess.run(['git', 'fetch', '--tags', '--force'], check=True)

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
