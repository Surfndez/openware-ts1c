/*
 * The page frame of a device module: a header (back, the title, the page's own action) over one page at a time, the
 * pages a stack. A page is { title, element, action?: Element, render?() }; render() is called when it shows. Every page
 * above the first has a history entry, so the phone's back gesture goes back a page instead of leaving the app and its
 * link.
 */

export function createPages(container) {
    const stack = [];
    const back = document.createElement('button');
    const title = document.createElement('h1');
    const action = document.createElement('div');
    const header = document.createElement('header');
    const main = document.createElement('main');

    back.className = 'back';
    back.textContent = '‹';
    back.setAttribute('aria-label', 'Back');
    back.addEventListener('click', () => history.back());
    action.className = 'action';
    header.append(back, title, action);
    container.replaceChildren(header, main);

    function show() {
        const page = stack.at(-1);

        back.hidden = stack.length < 2;
        title.textContent = page.title;
        action.replaceChildren(...(page.action ? [page.action] : []));
        main.replaceChildren(page.element);
        page.render?.();
    }

    function onPop() {
        if (stack.length > 1) {
            stack.pop();
            show();
        }
    }

    window.addEventListener('popstate', onPop);

    return {
        push(page) {
            stack.push(page);
            if (stack.length > 1) {
                history.pushState({ page: stack.length }, '');
            }
            show();
        },

        top() {
            return stack.at(-1);
        },

        destroy() {
            window.removeEventListener('popstate', onPop);
            container.replaceChildren();
        },
    };
}
