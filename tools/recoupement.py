#!/usr/bin/env python3
"""recoupement.py — refait en Python la classification KEV du binaire.

Sert de contrôle indépendant : si la règle de classement change d'un côté et
pas de l'autre, la suite de tests le voit. Sortie : « kev_voies N », à comparer
au champ « kev_dans_voies » de --info.

usage : recoupement.py DOSSIER_FIXTURES
"""
import json
import sys


def contient(texte, motif):
    return motif in (texte or "").lower()


LINUX = ["linux", "red hat", "redhat", "canonical", "ubuntu", "debian", "suse",
         "fedoraproject", "fedora", "almalinux", "rocky", "kernel.org", "gnu",
         "systemd", "openssh", "glibc", "oracle linux", "centos", "archlinux",
         "x.org", "cups", "polkit", "sudo"]


def classer(editeur, produit):
    if contient(editeur, "microsoft") or contient(editeur, "windows") or contient(produit, "windows"):
        return 0
    if contient(editeur, "apple") or contient(editeur, "macos") or \
       contient(produit, "macos") or contient(produit, "os x"):
        return 1
    for mot in LINUX:
        if contient(editeur, mot) or contient(produit, mot):
            return 2
    return -1


def main():
    dossier = sys.argv[1]
    kev = json.load(open(f"{dossier}/kev.json"))
    par_voie = [0, 0, 0]
    ids = set()
    for v in kev["vulnerabilities"]:
        cid = v["cveID"]
        if cid in ids:
            continue
        ids.add(cid)
        os_ = classer(v.get("vendorProject", ""), v.get("product", ""))
        if os_ >= 0:
            par_voie[os_] += 1
    print(f"kev_total_python {len(ids)}")
    print(f"kev_win {par_voie[0]}")
    print(f"kev_mac {par_voie[1]}")
    print(f"kev_linux {par_voie[2]}")
    print(f"kev_voies {sum(par_voie)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
